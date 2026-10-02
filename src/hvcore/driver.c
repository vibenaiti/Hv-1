// ============================================================================
// driver.c — HvCore.sys: driver de controle (não-PnP).
// CDO \\.\HvCoreCtl com IOCTLs START/STOP/STATUS. O hypervisor só vive
// enquanto o serviço estiver carregado; unload é sincronizado pelo HvStop.
// ============================================================================
#include <ntddk.h>
#include <wdmsec.h>
#include <sddl.h>
#include "hvcore.h"

// GPA da tabela SMBIOS (fixo neste hardware: 0x77862000)
#define SMBIOS_GPA_BASE       0x77862000ULL
#define SMBIOS_GPA_PAGES      1
#define SMBIOS_UUID_OFF       0x4C    // offset do UUID no Type 1
#define SMBIOS_UUID_LEN       16      // 16 bytes UUID
#define SMBIOS_MAC_OFF        0x54    // offset do MAC dentro do UUID (últimos 6 bytes)
#define SMBIOS_MAC_LEN        6

static PDEVICE_OBJECT g_Cdo = NULL;
static UNICODE_STRING g_SymLink = {0};

// {3D5F1B92-8A4E-4C2D-B7E1-9F0A6C3D2E5B}
static const GUID GUID_DEVCLASS_HVCORE =
{ 0x3d5f1b92, 0x8a4e, 0x4c2d, { 0xb7, 0xe1, 0x9f, 0x0a, 0x6c, 0x3d, 0x2e, 0x5b } };

// External references
extern PVOID g_HwDiscoveryEngine;
extern TPM_FAKE_PROFILE g_TpmProfile;
extern BOOLEAN g_TpmMaskActive;
extern PEPT_STATE g_EptState;

// Sprint 6: Kernel-only wire structures used by METHOD_BUFFERED IOCTLs.
// Keep enum-valued fields as fixed-width integers so this translation unit does
// not depend on the user-mode hic_client.h/hic_policy.h headers.
typedef struct _HIC_MISSION_WAIT_REQUEST {
    UINT64 MissionId;
    UINT32 TimeoutMs;
    UINT32 Reserved;
} HIC_MISSION_WAIT_REQUEST, *PHIC_MISSION_WAIT_REQUEST;

typedef struct _HIC_MISSION_BUILD_REQUEST {
    UINT32 CompositeType;       // HIC_MISSION_TYPE on the client side
    UINT32 Padding;
    UINT64 CorrelationId;
    UINT32 Profile;             // AD_STEALTH_PROFILE on the client side
    UINT32 Reserved[3];
} HIC_MISSION_BUILD_REQUEST, *PHIC_MISSION_BUILD_REQUEST;

typedef struct _HIC_TELEMETRY_CONFIG {
    BOOLEAN Enabled;
    BOOLEAN OverwriteMode;
    UINT8 Padding[2];
    UINT32 MinSeverity;         // HIC_TELEMETRY_SEVERITY on the client side
    UINT8 Reserved[4];
} HIC_TELEMETRY_CONFIG, *PHIC_TELEMETRY_CONFIG;

C_ASSERT(sizeof(HIC_MISSION_WAIT_REQUEST) == 16);
C_ASSERT(sizeof(HIC_MISSION_BUILD_REQUEST) == 32);
C_ASSERT(sizeof(HIC_TELEMETRY_CONFIG) == 12);

static NTSTATUS HvComplete(PIRP irp, NTSTATUS st, ULONG_PTR info)
{
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS HvCreateClose(PDEVICE_OBJECT dev, PIRP irp)
{
    UNREFERENCED_PARAMETER(dev);
    return HvComplete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS HvDeviceControl(PDEVICE_OBJECT dev, PIRP irp)
{
    UNREFERENCED_PARAMETER(dev);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_HV_START:
        st = HvStart();
        break;
    case IOCTL_HV_STOP:
        st = HvStop();
        break;
    case IOCTL_HV_STATUS: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_STATUS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        HvGetStatus((PHV_STATUS)irp->AssociatedIrp.SystemBuffer);
        info = sizeof(HV_STATUS);
        break;
    }
    case IOCTL_HV_SHADOW_TEST: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_SHADOW_TEST_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        st = HvShadowSelfTest((PHV_SHADOW_TEST_RESULT)irp->AssociatedIrp.SystemBuffer);
        if (NT_SUCCESS(st)) info = sizeof(HV_SHADOW_TEST_RESULT);
        break;
    }
    case IOCTL_HV_SHADOW_LOAD_PROFILE: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL != sizeof(HV_SHADOW_PROFILE)) { st = STATUS_INVALID_PARAMETER; break; }
        st = HvShadowApplyProfile((const HV_SHADOW_PROFILE*)irp->AssociatedIrp.SystemBuffer);
        break;
    }
    case IOCTL_HV_SHADOW_UNLOAD_PROFILE:
        HvShadowResetProfile();
        st = STATUS_SUCCESS;
        break;
    case IOCTL_HV_SMBIOS_DISCOVER: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_SMBIOS_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        st = HvSmbiosDiscover((PHV_SMBIOS_INFO)irp->AssociatedIrp.SystemBuffer);
        if (NT_SUCCESS(st)) {
            info = sizeof(HV_SMBIOS_INFO);
            // Install SMBIOS EPT/NPT shadow intercept (Phase 3A.2)
            SmbiosOnDiscoverComplete((PHV_SMBIOS_INFO)irp->AssociatedIrp.SystemBuffer);
        }
        break;
    }
    case IOCTL_HV_P3CHECK: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_P3_CHECK)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        HvP3Check((PHV_P3_CHECK)irp->AssociatedIrp.SystemBuffer);
        info = sizeof(HV_P3_CHECK);
        break;
    }
    case IOCTL_HV_PCI_CFG: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (inL < sizeof(HV_PCI_CFG_REQ) || outL < sizeof(HV_PCI_CFG_REQ)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_PCI_CFG_REQ req = (PHV_PCI_CFG_REQ)irp->AssociatedIrp.SystemBuffer;
        if (req->Dev > 31 || req->Func > 7) { st = STATUS_INVALID_PARAMETER; break; }
        ULONG len = req->Length;
        if (!len || len > sizeof(req->Data)) len = sizeof(req->Data);
        ULONG got = HalGetBusDataByOffset(PCIConfiguration, req->Bus,
                                          (req->Dev << 3) | req->Func,
                                          req->Data, 0, len);
        if (!got) { st = STATUS_UNSUCCESSFUL; break; }
        req->Length = got;
        info = sizeof(HV_PCI_CFG_REQ);
        break;
    }
    case IOCTL_HV_MMIO_TRAP_SET: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        KdPrint(("HvCore/DBG: MMIO_TRAP_SET inL=%lu sizeof(HV_MMIO_TRAP_REQ)=%lu code=0x%X\n",
                 inL, sizeof(HV_MMIO_TRAP_REQ), sp->Parameters.DeviceIoControl.IoControlCode));
        KdPrint(("HvCore/DBG: SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT=%u\n", SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT));
        if (inL < sizeof(HV_MMIO_TRAP_REQ)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_MMIO_TRAP_REQ req = (PHV_MMIO_TRAP_REQ)irp->AssociatedIrp.SystemBuffer;
        KdPrint(("HvCore/DBG: req Gpa=0x%llX Pages=%u Mode=%u MaxHits=%llu\n",
                 req->Gpa, req->Pages, req->Mode, req->MaxHits));
        KdPrint(("HvCore/DBG: calling HvMmioTrapSet...\n"));
        st = HvMmioTrapSet(req->Gpa, req->Pages, req->MaxHits, req->Mode);
        KdPrint(("HvCore/DBG: HvMmioTrapSet returned 0x%X\n", st));
        break;
    }
    case IOCTL_HV_MMIO_EMUL_SET: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_MMIO_EMUL_REQ)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_MMIO_EMUL_REQ req = (PHV_MMIO_EMUL_REQ)irp->AssociatedIrp.SystemBuffer;
        st = HvMmioEmulSet(req->Gpa, req->Off, req->Len, (const UINT8*)&req->Value);
        break;
    }
    case IOCTL_HV_MMIO_TRAP_CLEAR: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        st = HvMmioTrapClear(*(UINT64*)irp->AssociatedIrp.SystemBuffer);
        break;
    }
    case IOCTL_HV_MMIO_STAT: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_MMIO_STAT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        HvMmioStat((PHV_MMIO_STAT)irp->AssociatedIrp.SystemBuffer);
        info = sizeof(HV_MMIO_STAT);
        break;
    }
    case IOCTL_HV_PHYS_WRITE: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        KdPrint(("HvCore/DBG: PHYS_WRITE inL=%lu sizeof(HV_PHYS_WRITE_REQ)=%lu code=0x%X\n",
                 inL, sizeof(HV_PHYS_WRITE_REQ), sp->Parameters.DeviceIoControl.IoControlCode));
        if (inL < sizeof(HV_PHYS_WRITE_REQ)) { 
            KdPrint(("HvCore/DBG: PHYS_WRITE BUFFER_TOO_SMALL inL=%lu expected=%lu\n", inL, sizeof(HV_PHYS_WRITE_REQ)));
            st = STATUS_BUFFER_TOO_SMALL; break; 
        }
        PHV_PHYS_WRITE_REQ req = (PHV_PHYS_WRITE_REQ)irp->AssociatedIrp.SystemBuffer;
        KdPrint(("HvCore/DBG: req Pa=0x%llX Len=%u\n", req->Pa, req->Len));
        st = HvPhysWrite(req->Pa, req->Data, req->Len);
        break;
    }
    // --- P5d Hardware Discovery Engine IOCTLs ---
    case IOCTL_HV_HW_DISCOVERY_START: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_HW_DISCOVERY_START)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_HW_DISCOVERY_START req = (PHV_HW_DISCOVERY_START)irp->AssociatedIrp.SystemBuffer;
        if (!g_HwDiscoveryEngine) { st = STATUS_DEVICE_NOT_READY; break; }
        // Apply config if provided
        if (req->ChunkSizeKB || req->MaxCyclesPerChunk || req->RescanIntervalMs) {
            HV_HW_DISCOVERY_CONFIG cfg = { req->ChunkSizeKB, req->MaxCyclesPerChunk, req->RescanIntervalMs };
            HwDiscoveryConfigure(g_HwDiscoveryEngine, &cfg);
        }
        st = HwDiscoveryStartScan(g_HwDiscoveryEngine);
        break;
    }
    case IOCTL_HV_HW_DISCOVERY_STOP: {
        if (!g_HwDiscoveryEngine) { st = STATUS_DEVICE_NOT_READY; break; }
        HwDiscoveryStopScan(g_HwDiscoveryEngine);
        st = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_HW_DISCOVERY_GET_TARGETS: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (inL < sizeof(HV_HW_DISCOVERY_GET_TARGETS) || outL < sizeof(HV_HW_DISCOVERY_GET_TARGETS)) {
            st = STATUS_BUFFER_TOO_SMALL; break;
        }
        if (!g_HwDiscoveryEngine) { st = STATUS_DEVICE_NOT_READY; break; }
        PHV_HW_DISCOVERY_GET_TARGETS req = (PHV_HW_DISCOVERY_GET_TARGETS)irp->AssociatedIrp.SystemBuffer;
        ULONG count = 0;
        st = HwDiscoveryGetTargets(g_HwDiscoveryEngine, req->Type, req->Targets, req->MaxTargets, &count);
        if (NT_SUCCESS(st)) {
            req->MaxTargets = count; // Return actual count
            info = sizeof(HV_HW_DISCOVERY_GET_TARGETS) - sizeof(req->Targets) + count * sizeof(HV_HW_TARGET);
        }
        break;
    }
    case IOCTL_HV_HW_DISCOVERY_CONFIG: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_HW_DISCOVERY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        if (!g_HwDiscoveryEngine) { st = STATUS_DEVICE_NOT_READY; break; }
        PHV_HW_DISCOVERY_CONFIG req = (PHV_HW_DISCOVERY_CONFIG)irp->AssociatedIrp.SystemBuffer;
        st = HwDiscoveryConfigure(g_HwDiscoveryEngine, req);
        break;
    }
    case IOCTL_HV_HW_DISCOVERY_RESCAN: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_HW_DISCOVERY_RESCAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        if (!g_HwDiscoveryEngine) { st = STATUS_DEVICE_NOT_READY; break; }
        PHV_HW_DISCOVERY_RESCAN req = (PHV_HW_DISCOVERY_RESCAN)irp->AssociatedIrp.SystemBuffer;
        st = HwDiscoveryRescanType(g_HwDiscoveryEngine, req->Type);
        break;
    }
    // --- P5d TPM Identity Masking IOCTLs ---
    case IOCTL_HV_TPM_MASK_GET_PROFILE: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_TPM_FAKE_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_TPM_FAKE_PROFILE out = (PHV_TPM_FAKE_PROFILE)irp->AssociatedIrp.SystemBuffer;
        // Convert internal profile to public format
        RtlCopyMemory(out, &g_TpmProfile, min(sizeof(*out), sizeof(g_TpmProfile)));
        info = sizeof(HV_TPM_FAKE_PROFILE);
        st = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_TPM_MASK_SET_PROFILE: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_TPM_FAKE_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_TPM_FAKE_PROFILE req = (PHV_TPM_FAKE_PROFILE)irp->AssociatedIrp.SystemBuffer;
        // Update internal profile with sanity checks
        TPM_FAKE_PROFILE internalProfile;
        RtlCopyMemory(&internalProfile, req, min(sizeof(internalProfile), sizeof(*req)));
        st = TpmMaskSetProfile(&internalProfile);
        if (NT_SUCCESS(st)) {
            RtlCopyMemory(&g_TpmProfile, &internalProfile, sizeof(g_TpmProfile));
        }
        break;
    }
    case IOCTL_HV_TPM_MASK_GET_STATE: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(ULONG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PULONG out = (PULONG)irp->AssociatedIrp.SystemBuffer;
        *out = g_TpmMaskActive ? 1 : 0;
        info = sizeof(ULONG);
        st = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_TPM_MASK_REGISTER_MMIO: {
        ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
        if (inL < sizeof(HV_TPM_MMIO_REGISTER)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        PHV_TPM_MMIO_REGISTER req = (PHV_TPM_MMIO_REGISTER)irp->AssociatedIrp.SystemBuffer;
        st = TpmMaskRegisterMmioRegion(req->GpaBase, req->Pages);
        break;
    }
    // --- P5d Hardware Self-Diagnostic IOCTLs ---
    case IOCTL_HV_HW_DIAG_RUN: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HW_DIAG_HEALTH_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        st = HwDiagRunAndValidate((PHW_DIAG_HEALTH_REPORT)irp->AssociatedIrp.SystemBuffer);
        if (NT_SUCCESS(st)) info = sizeof(HW_DIAG_HEALTH_REPORT);
        break;
    }
    case IOCTL_HV_HW_DIAG_GET_REPORT: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HW_DIAG_HEALTH_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        HwDiagGetLastReport((PHW_DIAG_HEALTH_REPORT)irp->AssociatedIrp.SystemBuffer);
        info = sizeof(HW_DIAG_HEALTH_REPORT);
        break;
    }
    // --- P5d Stress Test Framework IOCTLs ---
    case IOCTL_HV_STRESS_TEST_GET_STATE: {
        ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (outL < sizeof(HV_STRESS_TEST_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        // The stress test state is retrieved from the framework
        PHV_STRESS_TEST_STATE out = (PHV_STRESS_TEST_STATE)irp->AssociatedIrp.SystemBuffer;
        out->Running = HvStressTestIsRunning();
        out->ActiveTests = 0; // Would be populated from actual state
        out->ThreatsDetected = 0;
        info = sizeof(HV_STRESS_TEST_STATE);
        break;
    }
    case IOCTL_HV_STRESS_TEST_RUN: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_STRESS_TEST_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Run stress test suite
            PHV_STRESS_TEST_STATE out = (PHV_STRESS_TEST_STATE)irp->AssociatedIrp.SystemBuffer;
            if (g_Hv.Vcpus[0]) {
                STRESS_TEST_REPORT report;
                NTSTATUS stressSt = HvStressRunFullSuite(&report);
                if (NT_SUCCESS(stressSt)) {
                    out->Running = TRUE;
                    out->ActiveTests = 3; // TSC Drift, Cache Latency, Jitter Injection
                    out->ThreatsDetected = report.OverallPass ? 0 : 1;
                    out->LastTestTimestamp = report.Timestamp;
                    out->AvgVmExitLatency = report.CacheLatency.CacheHitLatencyAvg; // approximate
                    out->MaxVmExitLatency = report.TscDrift.MaxDriftCycles;
                    out->CacheHitLatency = report.CacheLatency.CacheHitLatencyAvg;
                    out->CacheMissLatency = report.CacheLatency.CacheMissLatencyAvg;
                    out->TscDrift = report.TscDrift.MaxDriftCycles;
                    RtlStringCbCopyA(out->StatusMessage, sizeof(out->StatusMessage),
                        report.OverallPass ? "ALL TESTS PASSED" : report.FailureReason);
                } else {
                    out->Running = FALSE;
                    out->ActiveTests = 0;
                    out->ThreatsDetected = 1;
                    out->LastTestTimestamp = __rdtsc();
                    RtlStringCbCopyA(out->StatusMessage, sizeof(out->StatusMessage), "FAIL-CLOSED TRIGGERED");
                }
            } else {
                out->Running = FALSE;
                out->ThreatsDetected = 1;
                RtlStringCbCopyA(out->StatusMessage, sizeof(out->StatusMessage), "Hypervisor not running");
            }
            info = sizeof(HV_STRESS_TEST_STATE);
            break;
        }
        // --- Ghost-Mode Stealth Engine IOCTLs ---
        case IOCTL_HV_GHOST_MODE_ACTIVATE: {
            st = GhostModeActivate();
            break;
        }
        case IOCTL_HV_GHOST_MODE_DEACTIVATE: {
            GhostModeDeactivate();
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_GHOST_MODE_GET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(ULONG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PULONG out = (PULONG)irp->AssociatedIrp.SystemBuffer;
            *out = (ULONG)GhostModeGetState();
            info = sizeof(ULONG);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_GHOST_MODE_SET_STATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(ULONG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PULONG in = (PULONG)irp->AssociatedIrp.SystemBuffer;
            st = GhostModeSetState((GHOST_MODE_STATE)*in);
            break;
        }
        case IOCTL_HV_GHOST_TELEMETRY_FLUSH: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT32 outSize = (PUINT32)irp->AssociatedIrp.SystemBuffer;
            PVOID outBuffer = (PVOID)((PUCHAR)irp->AssociatedIrp.SystemBuffer + sizeof(UINT32));
            UINT32 bufferSize = outL - sizeof(UINT32);
            st = GhostTelemetryFlushBuffer(outBuffer, bufferSize, outSize);
            if (NT_SUCCESS(st)) info = sizeof(UINT32) + *outSize;
            break;
        }
        case IOCTL_HV_GHOST_MODE_DUMP: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT32 outSize = (PUINT32)irp->AssociatedIrp.SystemBuffer;
            PVOID outBuffer = (PVOID)((PUCHAR)irp->AssociatedIrp.SystemBuffer + sizeof(UINT32));
            UINT32 bufferSize = outL - sizeof(UINT32);
            GhostModeDumpState(outBuffer, bufferSize, outSize);
            info = sizeof(UINT32) + *outSize;
            st = STATUS_SUCCESS;
            break;
        }
        // --- Stealth Communication Layer IOCTLs ---
        case IOCTL_HV_STEALTH_COMM_CREATE_SESSION: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PSTEALTH_SESSION session = NULL;
            st = StealthCommCreateSession(TRUE, &session);
            if (NT_SUCCESS(st)) {
                *(PUINT64)irp->AssociatedIrp.SystemBuffer = session->SessionId;
                info = sizeof(UINT64);
            }
            break;
        }
        case IOCTL_HV_STEALTH_COMM_DESTROY_SESSION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT64 sessionId = (PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = StealthCommDestroySession(*sessionId);
            break;
        }
        case IOCTL_HV_STEALTH_COMM_SEND: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(STEALTH_SEND_REQ) || outL < sizeof(STEALTH_SEND_RESP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PSTEALTH_SEND_REQ req = (PSTEALTH_SEND_REQ)irp->AssociatedIrp.SystemBuffer;
            PSTEALTH_SEND_RESP resp = (PSTEALTH_SEND_RESP)irp->AssociatedIrp.SystemBuffer;
            PSTEALTH_SESSION session = StealthCommFindSession(req->SessionId);
            if (!session) { st = STATUS_NOT_FOUND; break; }
            st = StealthCommBuildOutbound(session, req->MsgType, req->Payload, req->PayloadSize, resp->Buffer, &resp->BufferSize);
            if (NT_SUCCESS(st)) {
                resp->SessionId = session->SessionId;
                resp->MsgId = session->NextMessageId++;
                info = sizeof(STEALTH_SEND_RESP);
            }
            break;
        }
        case IOCTL_HV_STEALTH_COMM_RECEIVE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(STEALTH_RECEIVE_REQ) || outL < sizeof(STEALTH_RECEIVE_RESP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PSTEALTH_RECEIVE_REQ req = (PSTEALTH_RECEIVE_REQ)irp->AssociatedIrp.SystemBuffer;
            PSTEALTH_RECEIVE_RESP resp = (PSTEALTH_RECEIVE_RESP)irp->AssociatedIrp.SystemBuffer;
            PVOID payload = NULL;
            UINT32 payloadSize = 0;
            UINT64 sessionId = 0;
            st = StealthCommProcessInbound(req->Buffer, req->BufferSize, &payload, &payloadSize, &sessionId);
            if (NT_SUCCESS(st)) {
                resp->SessionId = sessionId;
                resp->PayloadSize = payloadSize;
                if (payloadSize <= outL - sizeof(STEALTH_RECEIVE_RESP)) {
                    RtlCopyMemory(resp->Payload, payload, payloadSize);
                    info = sizeof(STEALTH_RECEIVE_RESP) + payloadSize;
                } else {
                    st = STATUS_BUFFER_TOO_SMALL;
                }
            }
            break;
        }
        case IOCTL_HV_STEALTH_COMM_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(STEALTH_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PSTEALTH_STATS out = (PSTEALTH_STATS)irp->AssociatedIrp.SystemBuffer;
            StealthCommGetStatistics(&out->Sent, &out->Received, &out->Encrypted, &out->Decrypted);
            info = sizeof(STEALTH_STATS);
            st = STATUS_SUCCESS;
            break;
        }
        // --- Combat Adversary Engine IOCTLs ---
        case IOCTL_HV_COMBAT_START: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(ULONG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PULONG attackTypes = (PULONG)irp->AssociatedIrp.SystemBuffer;
            st = CombatAdversaryStart((COMBAT_ATTACK_TYPE)*attackTypes, TRUE);
            break;
        }
        case IOCTL_HV_COMBAT_STOP: {
            st = CombatAdversaryStop();
            break;
        }
        case IOCTL_HV_COMBAT_PAUSE: {
            st = CombatAdversaryPause();
            break;
        }
        case IOCTL_HV_COMBAT_RESUME: {
            st = CombatAdversaryResume();
            break;
        }
        case IOCTL_HV_COMBAT_GET_DASHBOARD: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(COMBAT_EVASION_DASHBOARD)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            CombatAdversaryGetDashboard((PCOMBAT_EVASION_DASHBOARD)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(COMBAT_EVASION_DASHBOARD);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_COMBAT_GET_TIMING_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(TIMING_ATTACK_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = CombatAdversaryGetTimingStats((PTIMING_ATTACK_STATS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(TIMING_ATTACK_STATS);
            break;
        }
        case IOCTL_HV_COMBAT_GET_MEMORY_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT64) * 3) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT64 out = (PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = CombatAdversaryGetMemoryStats(&out[0], &out[1], &out[2]);
            if (NT_SUCCESS(st)) info = sizeof(UINT64) * 3;
            break;
        }
        case IOCTL_HV_COMBAT_GET_STATE_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT64) * 2 + sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT64 out = (PUINT64)irp->AssociatedIrp.SystemBuffer;
            PBOOLEAN gapDetected = (PBOOLEAN)(out + 2);
            st = CombatAdversaryGetStateStats(&out[0], &out[1], gapDetected);
            if (NT_SUCCESS(st)) info = sizeof(UINT64) * 2 + sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_COMBAT_GET_COMM_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(COMM_STRESS_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = CombatAdversaryGetCommStats((PCOMM_STRESS_STATS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(COMM_STRESS_STATS);
            break;
        }
        case IOCTL_HV_COMBAT_CONFIGURE: {
            // Configuration IOCTL - parse input buffer for specific config
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(ULONG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PULONG configType = (PULONG)irp->AssociatedIrp.SystemBuffer;
            // Additional config parsing would go here
            st = STATUS_SUCCESS;
            break;
        }
        // --- Sprint 3: Hypervisor Stress & VM-Exit Resilience IOCTLs ---
        case IOCTL_HV_SPRINT3_RUN_VMEXIT_STORM: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_VMEXIT_STORM_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunVmExitStorm((PSPRINT3_VMEXIT_STORM_RESULT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_VMEXIT_STORM_RESULT);
            break;
        }
        case IOCTL_HV_SPRINT3_RUN_EPT_STRESS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_EPT_VIOLATION_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunEptViolationStress((PSPRINT3_EPT_VIOLATION_RESULT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_EPT_VIOLATION_RESULT);
            break;
        }
        case IOCTL_HV_SPRINT3_RUN_TSC_SYNC: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_TSC_SYNC_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunTscSyncAttack((PSPRINT3_TSC_SYNC_RESULT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_TSC_SYNC_RESULT);
            break;
        }
        case IOCTL_HV_SPRINT3_RUN_CONTEXT_TEST: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_CONTEXT_CORRUPTION_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunContextCorruptionTest((PSPRINT3_CONTEXT_CORRUPTION_RESULT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_CONTEXT_CORRUPTION_RESULT);
            break;
        }
        case IOCTL_HV_SPRINT3_RUN_INT_STORM: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_INTERRUPT_STORM_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunInterruptStorm((PSPRINT3_INTERRUPT_STORM_RESULT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_INTERRUPT_STORM_RESULT);
            break;
        }
        case IOCTL_HV_SPRINT3_RUN_FULL_SUITE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_STRESS_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!Sprint3IsRunning()) {
                st = Sprint3RunFullSuite((PSPRINT3_STRESS_REPORT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(SPRINT3_STRESS_REPORT);
            break;
        }
        case IOCTL_HV_SPRINT3_GET_REPORT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT3_STRESS_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            Sprint3GetLastReport((PSPRINT3_STRESS_REPORT)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(SPRINT3_STRESS_REPORT);
            st = STATUS_SUCCESS;
            break;
        }

        case IOCTL_HV_SPRINT4_SET_PROFILE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_PROFILE_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetProfile((PSPRINT4_PROFILE_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_GET_PROFILE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT4_PROFILE_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            SpoofingGetProfile((PSPRINT4_PROFILE_CONFIG)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(SPRINT4_PROFILE_CONFIG);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT4_SET_MSR_SPOOF: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_MSR_SPOOF_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetMsrSpoof((PSPRINT4_MSR_SPOOF_ENTRY)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_SET_CPUID_SPOOF: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_CPUID_SPOOF_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetCpuidSpoof((PSPRINT4_CPUID_SPOOF_ENTRY)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_SET_CR_SHADOW: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_CR_SHADOW_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetCrShadow((PSPRINT4_CR_SHADOW_ENTRY)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_SET_EPT_SPOOF: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_EPT_SPOOF_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetEptSpoof((PSPRINT4_EPT_SPOOF_ENTRY)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_SET_PCI_SPOOF: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(SPRINT4_PCI_SPOOF_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = SpoofingSetPciSpoof((PSPRINT4_PCI_SPOOF_ENTRY)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT4_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(SPRINT4_SPOOFING_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            SpoofingGetStats((PSPRINT4_SPOOFING_STATS)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(SPRINT4_SPOOFING_STATS);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT4_RESET_ALL: {
            SpoofingResetAll();
            st = STATUS_SUCCESS;
            break;
        }
        // --- Sprint 5: Anti-Detection & Side-Channel Mitigation IOCTLs ---
        case IOCTL_HV_SPRINT5_SET_PROFILE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_STEALTH_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = AntiDetectionSetProfile(*(PAD_STEALTH_PROFILE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT5_GET_PROFILE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(AD_STEALTH_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            *(PAD_STEALTH_PROFILE)irp->AssociatedIrp.SystemBuffer = AntiDetectionGetProfile();
            info = sizeof(AD_STEALTH_PROFILE);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT5_SET_TSC_MODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_TSC_COMPENSATION_MODE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            AntiDetectionSetTscCompensationMode(*(PAD_TSC_COMPENSATION_MODE)irp->AssociatedIrp.SystemBuffer);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT5_SET_CACHE_STRATEGY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_CACHE_STRATEGY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            AntiDetectionSetCacheStrategy(*(PAD_CACHE_STRATEGY)irp->AssociatedIrp.SystemBuffer);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT5_SET_BP_STRATEGY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_BP_STRATEGY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            AntiDetectionSetBpStrategy(*(PAD_BP_STRATEGY)irp->AssociatedIrp.SystemBuffer);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT5_HIDE_STRUCTURE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_HIDDEN_ENTRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PAD_HIDDEN_ENTRY entry = (PAD_HIDDEN_ENTRY)irp->AssociatedIrp.SystemBuffer;
            st = AntiDetectionHideStructure(entry->Type, entry->GpaBase, entry->PageCount);
            break;
        }
        case IOCTL_HV_SPRINT5_UNHIDE_STRUCTURE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(AD_HIDDEN_STRUCTURE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = AntiDetectionUnhideStructure(*(PAD_HIDDEN_STRUCTURE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_SPRINT5_RUN_FULL_SUITE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(AD_STEALTH_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (!AntiDetectionIsRunning()) {
                st = AntiDetectionRunFullSuite((PAD_STEALTH_REPORT)irp->AssociatedIrp.SystemBuffer);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
            if (NT_SUCCESS(st)) info = sizeof(AD_STEALTH_REPORT);
            break;
        }
        case IOCTL_HV_SPRINT5_GET_REPORT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(AD_STEALTH_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            AntiDetectionGetLastReport((PAD_STEALTH_REPORT)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(AD_STEALTH_REPORT);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_SPRINT5_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(AD_STEALTH_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            AntiDetectionGetStats((PAD_STEALTH_REPORT)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(AD_STEALTH_REPORT);
            st = STATUS_SUCCESS;
            break;
        }
        // --- Sprint 6: Mission Control & Orchestration IOCTLs ---
        case IOCTL_HV_MISSION_SUBMIT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_MISSION_REQUEST)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64 missionId = 0;
            st = HicMissionSubmit((PHIC_MISSION_REQUEST)irp->AssociatedIrp.SystemBuffer, &missionId);
            if (NT_SUCCESS(st)) {
                if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(UINT64)) {
                    *(PUINT64)irp->AssociatedIrp.SystemBuffer = missionId;
                    info = sizeof(UINT64);
                }
            }
            break;
        }
        case IOCTL_HV_MISSION_GET_STATUS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT64) || outL < sizeof(HIC_MISSION_STATUS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64 missionId = *(PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = HicMissionGetStatus(missionId, (PHIC_MISSION_STATUS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_MISSION_STATUS);
            break;
        }
        case IOCTL_HV_MISSION_WAIT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_MISSION_WAIT_REQUEST) || outL < sizeof(HIC_MISSION_STATUS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_MISSION_WAIT_REQUEST waitReq = (PHIC_MISSION_WAIT_REQUEST)irp->AssociatedIrp.SystemBuffer;
            st = HicMissionWait(waitReq->MissionId, waitReq->TimeoutMs, (PHIC_MISSION_STATUS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_MISSION_STATUS);
            break;
        }
        case IOCTL_HV_MISSION_CANCEL: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64 missionId = *(PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = HicMissionCancel(missionId);
            break;
        }
        case IOCTL_HV_MISSION_BUILD_COMPOSITE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_MISSION_BUILD_REQUEST) || outL < sizeof(HIC_MISSION_REQUEST)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_MISSION_BUILD_REQUEST buildReq = (PHIC_MISSION_BUILD_REQUEST)irp->AssociatedIrp.SystemBuffer;
            PHIC_MISSION_REQUEST outReq = (PHIC_MISSION_REQUEST)irp->AssociatedIrp.SystemBuffer;
            
            switch (buildReq->CompositeType) {
                case HIC_MISSION_SPOOF_DEVICE_IDENTITY:
                    st = HicBuildMission_SpoofDeviceIdentity(outReq, buildReq->CorrelationId);
                    break;
                case HIC_MISSION_SPOOF_NETWORK_STACK:
                    st = HicBuildMission_SpoofNetworkStack(outReq, buildReq->CorrelationId);
                    break;
                case HIC_MISSION_SPOOF_STORAGE_STACK:
                    st = HicBuildMission_SpoofStorageStack(outReq, buildReq->CorrelationId);
                    break;
                case HIC_MISSION_STEALTH_PROFILE_SWITCH:
                    st = HicBuildMission_StealthProfileSwitch(outReq, buildReq->Profile, buildReq->CorrelationId);
                    break;
                case HIC_MISSION_HARDWARE_REPROFILE:
                    st = HicBuildMission_HardwareReprofile(outReq, buildReq->CorrelationId);
                    break;
                default:
                    st = STATUS_INVALID_PARAMETER;
            }
            if (NT_SUCCESS(st)) info = sizeof(HIC_MISSION_REQUEST);
            break;
        }
        // --- Telemetry & Observability IOCTLs ---
        case IOCTL_HV_TELEMETRY_QUERY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_TELEMETRY_QUERY) || outL < sizeof(HIC_TELEMETRY_EVENT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_TELEMETRY_QUERY query = (PHIC_TELEMETRY_QUERY)irp->AssociatedIrp.SystemBuffer;
            UINT32 count = 0;
            st = HicTelemetryQuery(query, (PHIC_TELEMETRY_EVENT)irp->AssociatedIrp.SystemBuffer, 
                                   (outL / sizeof(HIC_TELEMETRY_EVENT)), &count);
            if (NT_SUCCESS(st)) info = count * sizeof(HIC_TELEMETRY_EVENT);
            break;
        }
        case IOCTL_HV_TELEMETRY_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_TELEMETRY_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTelemetryGetStats((PHIC_TELEMETRY_STATS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_TELEMETRY_STATS);
            break;
        }
        case IOCTL_HV_TELEMETRY_GET_CORRELATION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT64) || outL < sizeof(HIC_CORRELATION_CONTEXT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64 correlationId = *(PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = HicTelemetryGetCorrelationContext(correlationId, (PHIC_CORRELATION_CONTEXT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_CORRELATION_CONTEXT);
            break;
        }
        case IOCTL_HV_TELEMETRY_ANALYZE_MISSION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT64) || outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64 missionId = *(PUINT64)irp->AssociatedIrp.SystemBuffer;
            UINT32 outSize = 0;
            st = HicTelemetryAnalyzeMission(missionId, irp->AssociatedIrp.SystemBuffer, outL, &outSize);
            if (NT_SUCCESS(st)) info = outSize;
            break;
        }
        case IOCTL_HV_TELEMETRY_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_TELEMETRY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_TELEMETRY_CONFIG cfg = (PHIC_TELEMETRY_CONFIG)irp->AssociatedIrp.SystemBuffer;
            HicTelemetrySetEnabled(cfg->Enabled);
            HicTelemetrySetOverflowMode(cfg->OverwriteMode);
            HicTelemetrySetSeverityFilter(cfg->MinSeverity);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_TELEMETRY_FLUSH: {
            HicTelemetryFlush();
            st = STATUS_SUCCESS;
            break;
        }
        // --- Sprint 10: Integrity Monitor IOCTLs ---
        case IOCTL_HV_INTEGRITY_CHECK: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_INTEGRITY_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicIntegrityMonitorCheckAll((PHIC_INTEGRITY_REPORT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_INTEGRITY_REPORT);
            break;
        }
        case IOCTL_HV_INTEGRITY_GET_STATUS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN healthy = HicIntegrityMonitorIsHealthy();
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = healthy;
            info = sizeof(BOOLEAN);
            break;
        }
        // --- Sprint 10: Kernel Persistence IOCTLs ---
        case IOCTL_HV_PERSISTENCE_SAVE_PROFILE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_HARDWARE_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPersistenceKernelSaveProfile((PHIC_HARDWARE_PROFILE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_PERSISTENCE_LOAD_PROFILE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_HARDWARE_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPersistenceKernelLoadProfile((PHIC_HARDWARE_PROFILE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_HARDWARE_PROFILE);
            break;
        }
        case IOCTL_HV_PERSISTENCE_SAVE_POLICY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_POLICY_DOCUMENT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPersistenceKernelSavePolicy(irp->AssociatedIrp.SystemBuffer, inL);
            break;
        }
        case IOCTL_HV_PERSISTENCE_LOAD_POLICY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_POLICY_DOCUMENT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 outSize = 0;
            st = HicPersistenceKernelLoadPolicy(irp->AssociatedIrp.SystemBuffer, &outSize);
            if (NT_SUCCESS(st)) info = outSize;
            break;
        }
        case IOCTL_HV_PERSISTENCE_RESTORE_BOOT: {
            st = HicPersistenceKernelRestoreBootProfile();
            break;
        }
        // --- Sprint 12: Ghost Mode & Detection Evasion IOCTLs ---
        case IOCTL_HV_ETW_REGISTER_MASK: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_ETW_PROVIDER_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicEtwRegisterProviderMask((PHIC_ETW_PROVIDER_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ETW_UNREGISTER_MASK: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(GUID)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicEtwUnregisterProviderMask((PGUID)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ETW_SET_SUPPRESSION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HicEtwSetGlobalSuppression(*(PBOOLEAN)irp->AssociatedIrp.SystemBuffer);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_DEBUGGER_DETECT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_DEBUGGER_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicDebuggerDetect((PHIC_DEBUGGER_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_DEBUGGER_STATE);
            break;
        }
        case IOCTL_HV_DEBUGGER_SET_MITIGATION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_DEBUGGER_MITIGATION)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicDebuggerSetMitigation(*(PHIC_DEBUGGER_MITIGATION)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TIMER_MASK_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (sp->Parameters.DeviceIoControl.IoControlCode & 0x00000001) { // Simplified check
                if (inL < sizeof(HIC_TIMER_MASK_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
                st = HicTimerMaskingConfigure((PHIC_TIMER_MASK_CONFIG)irp->AssociatedIrp.SystemBuffer);
            } else {
                if (outL < sizeof(HIC_TIMER_MASK_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
                st = HicTimerMaskingGetConfig((PHIC_TIMER_MASK_CONFIG)irp->AssociatedIrp.SystemBuffer);
                if (NT_SUCCESS(st)) info = sizeof(HIC_TIMER_MASK_CONFIG);
            }
            break;
        }
        case IOCTL_HV_MUTATION_TRIGGER: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_MUTATION_TRIGGER)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_MUTATION_TRIGGER trigger = *(PHIC_MUTATION_TRIGGER)irp->AssociatedIrp.SystemBuffer;
            st = HicMutationTrigger(trigger, HIC_THREAT_NONE);
            break;
        }
        case IOCTL_HV_MUTATION_GENERATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_MUTATION_SCOPE) || outL < sizeof(HIC_MUTATED_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_MUTATION_SCOPE scope = *(PHIC_MUTATION_SCOPE)irp->AssociatedIrp.SystemBuffer;
            st = HicMutationGenerateAndApply(scope, (PHIC_MUTATED_PROFILE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_MUTATED_PROFILE);
            break;
        }
        case IOCTL_HV_MUTATION_FINGERPRINT_MASK: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            if (sp->Parameters.DeviceIoControl.IoControlCode & 0x00000001) {
                st = HicMutationConfigureFingerprintMask(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            } else {
                if (outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
                *(PUINT32)irp->AssociatedIrp.SystemBuffer = HicMutationGetFingerprintMask();
                info = sizeof(UINT32);
            }
            break;
        }
        // --- Sprint 13: Obfuscation & Hardened Execution IOCTLs ---
        case IOCTL_HV_OBFUSCATION_SET_TECHNIQUES: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicObfuscationSetTechniques(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_OBFUSCATION_GET_TECHNIQUES: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            *(PUINT32)irp->AssociatedIrp.SystemBuffer = HicObfuscationGetTechniques();
            info = sizeof(UINT32);
            break;
        }
        case IOCTL_HV_OBFUSCATION_CREATE_PREDICATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_OPAQUE_PREDICATE_TYPE) || outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_OPAQUE_PREDICATE_TYPE type = *(PHIC_OPAQUE_PREDICATE_TYPE)irp->AssociatedIrp.SystemBuffer;
            UINT32 predId = 0;
            st = HicObfuscationCreateOpaquePredicate(type, "User", &predId);
            if (NT_SUCCESS(st)) {
                *(PUINT32)irp->AssociatedIrp.SystemBuffer = predId;
                info = sizeof(UINT32);
            }
            break;
        }
        case IOCTL_HV_OBFUSCATION_EVAL_PREDICATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 predId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN result = HicObfuscationEvaluatePredicate(predId);
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = result;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_STRING_ENCRYPT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_ENCRYPTED_STRING) || outL < sizeof(HIC_ENCRYPTED_STRING)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_ENCRYPTED_STRING enc = (PHIC_ENCRYPTED_STRING)irp->AssociatedIrp.SystemBuffer;
            CHAR plaintext[1024];
            // Read plaintext from input buffer (simplified)
            RtlCopyMemory(plaintext, enc->EncryptedData, min(enc->EncryptedSize, 1023));
            plaintext[1023] = 0;
            st = HicStringEncrypt(plaintext, enc);
            break;
        }
        case IOCTL_HV_STRING_DECRYPT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_ENCRYPTED_STRING) || outL < 1024) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PHIC_ENCRYPTED_STRING enc = (PHIC_ENCRYPTED_STRING)irp->AssociatedIrp.SystemBuffer;
            CHAR plaintext[1024];
            st = HicStringDecrypt(enc, plaintext, 1024);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, plaintext, strlen(plaintext) + 1);
                info = (ULONG)strlen(plaintext) + 1;
            }
            break;
        }
        case IOCTL_HV_EPT_PROTECT_CODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicEptProtectCodePages(params[0], (UINT32)(UINT64)params[1]);
            break;
        }
        case IOCTL_HV_EPT_UNPROTECT_CODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicEptUnprotectCodePages(params[0], (UINT32)(UINT64)params[1]);
            break;
        }
        case IOCTL_HV_DR_VIRT_ENABLE: {
            // Enable DR virtualization for current vCPU
            // Requires vCPU context - simplified
            st = HicDrVirtualizationEnable(NULL); // Would need vCPU
            break;
        }
        case IOCTL_HV_DR_VIRT_DISABLE: {
            st = HicDrVirtualizationDisable(NULL);
            break;
        }
        case IOCTL_HV_CANARY_VERIFY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64) + sizeof(PVOID) + sizeof(PVOID)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64* params = (UINT64*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = HicStackCanaryVerify(params[0], (PVOID)params[1], (PVOID)params[2]);
            if (!valid) st = STATUS_ACCESS_DENIED;
            break;
        }
        case IOCTL_HV_ANTI_PATTERN_ENABLE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAntiPatternEnable(*(PBOOLEAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        // --- Sprint 14: Polymorphic Engine & Binary Diversity IOCTLs ---
        case IOCTL_HV_POLY_GENERATE_CONFIG: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_DEPLOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPolyGenerateDeployConfig((PHIC_DEPLOY_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_DEPLOY_CONFIG);
            break;
        }
        case IOCTL_HV_POLY_APPLY_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_DEPLOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPolyApplyPolymorphism((PHIC_DEPLOY_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_POLY_SHUFFLE_BLOCKS: {
            st = HicPolyShuffleCodeBlocks();
            break;
        }
        case IOCTL_HV_POLY_SUBSTITUTE_INSTR: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicPolySubstituteInstructions(params[0], (UINT32)(UINT64)params[1], (UINT32)(UINT64)params[2]);
            break;
        }
        case IOCTL_HV_POLY_INJECT_JUNK: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicPolyInjectJunkCode(params[0], (UINT32)(UINT64)params[1], (UINT32)(UINT64)params[2]);
            break;
        }
        case IOCTL_HV_POLY_MASK_CONSTANTS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicPolyMaskConstants(params[0], (UINT32)(UINT64)params[1], (UINT32)(UINT64)params[2]);
            break;
        }
        case IOCTL_HV_POLY_DIVERSIFY_STRINGS: {
            st = HicPolyDiversifyStrings();
            break;
        }
        case IOCTL_HV_POLY_VERIFY_INTEGRITY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicPolyVerifyIntegrity(params[0], (UINT32)(UINT64)params[1]));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_POLY_SELF_TEST: {
            st = HicPolyRunSelfTest();
            break;
        }
        case IOCTL_HV_POLY_MEASURE_OVERHEAD: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(double)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            double overhead = 0.0;
            st = HicPolyMeasureOverhead(params[0], (UINT32)(UINT64)params[1], &overhead);
            if (NT_SUCCESS(st)) {
                *(double*)irp->AssociatedIrp.SystemBuffer = overhead;
                info = sizeof(double);
            }
            break;
        }
        case IOCTL_HV_POLY_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPolyGetStats(irp->AssociatedIrp.SystemBuffer, outL, (PUINT32)&info);
            break;
        }
        case IOCTL_HV_POLY_GENERATE_DEPLOY_KEY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_DEPLOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicPolyGenerateDeployConfig((PHIC_DEPLOY_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_DEPLOY_CONFIG);
            break;
        }
        // --- Sprint 15: Relocation Engine & Adaptive Polymorphism IOCTLs ---
        case IOCTL_HV_RELOC_BUILD_MAP: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(HIC_RELOCATION_MAP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicRelocationBuildMap(params[0], (UINT32)(UINT64)params[1], (PHIC_RELOCATION_MAP)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_RELOCATION_MAP);
            break;
        }
        case IOCTL_HV_RELOC_APPLY_MAP: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_RELOCATION_MAP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicRelocationApplyMap((PHIC_RELOCATION_MAP)irp->AssociatedIrp.SystemBuffer, NULL, 0); // Would need image base
            break;
        }
        case IOCTL_HV_RELOC_UPDATE_SHUFFLE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32*) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            // Simplified - would need old map and shuffle map
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_RELOC_VERIFY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicRelocationVerifyIntegrity(&g_RelocationMap, params[0]));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_ADAPTIVE_SET_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_ADAPTIVE_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAdaptiveSetConfig((PHIC_ADAPTIVE_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ADAPTIVE_GET_CONFIG: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_ADAPTIVE_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAdaptiveGetConfig((PHIC_ADAPTIVE_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_ADAPTIVE_CONFIG);
            break;
        }
        case IOCTL_HV_ADAPTIVE_ON_THREAT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_THREAT_LEVEL)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAdaptiveOnThreatLevelChange(*(PHIC_THREAT_LEVEL)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ADAPTIVE_ON_DETECTION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < 64) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAdaptiveOnDetectionEvent((PCHAR)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ADAPTIVE_ON_LATENCY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64) + sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64* params = (UINT64*)irp->AssociatedIrp.SystemBuffer;
            st = HicAdaptiveOnLatencyExceeded(params[0], params[1]);
            break;
        }
        case IOCTL_HV_ADAPTIVE_TRIGGER_MUTATION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_MUTATION_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAdaptiveTriggerRuntimeMutation((PHIC_MUTATION_PLAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ADAPTIVE_GET_PLAN: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_MUTATION_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Return current plan
            RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, &g_CurrentMutationPlan, sizeof(HIC_MUTATION_PLAN));
            info = sizeof(HIC_MUTATION_PLAN);
            break;
        }
        case IOCTL_HV_ENTROPY_GENERATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_ENTROPY_CONFIG) || outL < sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_ENTROPY_CONFIG* cfg = (HIC_ENTROPY_CONFIG*)irp->AssociatedIrp.SystemBuffer;
            UINT64 value = 0;
            st = HicEntropyGenerateValue(cfg, &value);
            if (NT_SUCCESS(st)) {
                *(PUINT64)irp->AssociatedIrp.SystemBuffer = value;
                info = sizeof(UINT64);
            }
            break;
        }
        case IOCTL_HV_ENTROPY_GENERATE_SERIAL: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_VENDOR_ID) || outL < 64) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_VENDOR_ID vendor = *(PHIC_VENDOR_ID)irp->AssociatedIrp.SystemBuffer;
            CHAR serial[64];
            st = HicEntropyGenerateSerial(vendor, serial, 64);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, serial, 64);
                info = 64;
            }
            break;
        }
        case IOCTL_HV_ENTROPY_GENERATE_MAC: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_VENDOR_ID) || outL < 6) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_VENDOR_ID vendor = *(PHIC_VENDOR_ID)irp->AssociatedIrp.SystemBuffer;
            UINT8 mac[6];
            st = HicEntropyGenerateMac(vendor, mac);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, mac, 6);
                info = 6;
            }
            break;
        }
        case IOCTL_HV_ENTROPY_GENERATE_UUID: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 16) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT8 uuid[16];
            st = HicEntropyGenerateUuid(uuid);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, uuid, 16);
                info = 16;
            }
            break;
        }
        case IOCTL_HV_ANTIPATTERN_SCAN: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(HIC_PATTERN_DETECTION)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            UINT32 count = 0;
            st = HicAntiPatternScanCode(params[0], (UINT32)(UINT64)params[1], (PHIC_PATTERN_DETECTION)irp->AssociatedIrp.SystemBuffer, outL / sizeof(HIC_PATTERN_DETECTION), &count);
            if (NT_SUCCESS(st)) info = count * sizeof(HIC_PATTERN_DETECTION);
            break;
        }
        case IOCTL_HV_ANTIPATTERN_VALIDATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicAntiPatternValidateMutation(params[0], (UINT32)(UINT64)params[1]));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_ANTIPATTERN_VALIDATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicAntiPatternValidateMutation(params[0], (UINT32)(UINT64)params[1]));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        // --- Sprint 16: Hot-Patching Engine & Runtime Resilience IOCTLs ---
        case IOCTL_HV_HOTPATCH_REGISTER_MODULE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32) + 64 + sizeof(PVOID) + sizeof(UINT32) + sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicHotPatchRegisterModule((UINT32)(UINT64)params[0], (PCHAR)params[1], params[2], (UINT32)(UINT64)params[3], (BOOLEAN)(UINT64)params[4]);
            break;
        }
        case IOCTL_HV_HOTPATCH_CREATE_SHADOW: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchCreateShadowPages(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_BUILD_LAYOUT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_HOTPATCH_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchBuildShadowLayout((PHIC_HOTPATCH_PLAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_VALIDATE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 moduleId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicHotPatchValidateShadowLayout(moduleId));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_HOTPATCH_ATOMIC_SWITCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchAtomicSwitch(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_ROLLBACK: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchRollback(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_PAUSE_VCPUS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32* params = (UINT32*)irp->AssociatedIrp.SystemBuffer;
            st = HicHotPatchPauseVcpus(params[0], params[1]);
            break;
        }
        case IOCTL_HV_HOTPATCH_RESUME_VCPUS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchResumeVcpus(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_REENCRYPT_STRINGS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchReencryptStrings(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_ROTATE_KEYS: {
            st = HicHotPatchRotateStringKeys();
            st = HicHotPatchRotateStackCanaryKeys();
            break;
        }
        case IOCTL_HV_HOTPATCH_EXECUTE_PLAN: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_HOTPATCH_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchExecutePlan((PHIC_HOTPATCH_PLAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_HOTPATCH_GET_STATUS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_HOTPATCH_CONTEXT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchGetStatus(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_HOTPATCH_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHotPatchGetStats(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_RUNTIME_VALIDATE_CODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 moduleId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicRuntimeValidateCodeIntegrity(moduleId));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_RUNTIME_VALIDATE_DATA: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 moduleId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicRuntimeValidateDataIntegrity(moduleId));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_RUNTIME_DETECT_SCANNER: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN detected = NT_SUCCESS(HicRuntimeDetectMemoryScanner());
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = detected;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_RUNTIME_ON_LATENCY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64) + sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64* params = (UINT64*)irp->AssociatedIrp.SystemBuffer;
            st = HicRuntimeOnLatencyBudgetExceeded(params[0], params[1]);
            break;
        }
        // --- Sprint 17: Timing-Constant Switch & Side-Channel Hardening IOCTLs ---
        case IOCTL_HV_TIMING_CONFIGURE_CONSTANT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_CONSTANT_TIME_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingConfigureConstantTime((PHIC_CONSTANT_TIME_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TIMING_GET_CONFIG: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_CONSTANT_TIME_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingGetConfig((PHIC_CONSTANT_TIME_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_CONSTANT_TIME_CONFIG);
            break;
        }
        case IOCTL_HV_TIMING_CONFIGURE_SIDECHAN: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_SIDE_CHANNEL_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingConfigureSideChannel((PHIC_SIDE_CHANNEL_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TIMING_GET_SIDECHAN_CONFIG: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_SIDE_CHANNEL_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingGetSideChannelConfig((PHIC_SIDE_CHANNEL_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_SIDE_CHANNEL_CONFIG);
            break;
        }
        case IOCTL_HV_TIMING_SANITIZE_CACHE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingSanitizeCache(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TIMING_SANITIZE_BRANCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingSanitizeBranchPredictor(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TIMING_FLUSH_TLB: {
            st = HicTimingFlushTlb();
            break;
        }
        case IOCTL_HV_TIMING_NORMALIZE_INTERRUPT: {
            st = HicTimingNormalizeInterruptLatency();
            break;
        }
        case IOCTL_HV_TIMING_CONSTANT_MEMCPY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicTimingConstantTimeMemcpy(params[0], params[1], (UINT32)(UINT64)params[2]);
            break;
        }
        case IOCTL_HV_TIMING_CONSTANT_MEMSET: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(UINT8) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            st = HicTimingConstantTimeMemset(params[0], (UINT8)(UINT64)params[1], (UINT32)(UINT64)params[2]);
            break;
        }
        case IOCTL_HV_TIMING_CONSTANT_COMPARE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(PVOID) + sizeof(PVOID) + sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PVOID* params = (PVOID*)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN equal = FALSE;
            st = HicTimingConstantTimeCompare(params[0], params[1], (UINT32)(UINT64)params[2], &equal);
            if (NT_SUCCESS(st)) {
                *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = equal;
                info = sizeof(BOOLEAN);
            }
            break;
        }
        case IOCTL_HV_TIMING_GET_STATISTICS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_TIMING_STATISTICS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingGetStatistics((PHIC_TIMING_STATISTICS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_TIMING_STATISTICS);
            break;
        }
        case IOCTL_HV_TIMING_GET_HISTORY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(HIC_TIMING_SAMPLE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 count = 0;
            st = HicTimingGetHistory(irp->AssociatedIrp.SystemBuffer, outL, &count);
            if (NT_SUCCESS(st)) info = count * sizeof(HIC_TIMING_SAMPLE);
            break;
        }
        case IOCTL_HV_TIMING_RESET_STATS: {
            HicTimingResetStatistics();
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_TIMING_WRAP_SWITCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_HOTPATCH_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicTimingWrapHotPatchSwitch((PHIC_HOTPATCH_PLAN)irp->AssociatedIrp.SystemBuffer, HicHotPatchExecutePlan);
            break;
        }
        case IOCTL_HV_TIMING_VALIDATE_SWITCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 moduleId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicTimingValidateSwitchIntegrity(moduleId));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        case IOCTL_HV_TIMING_VALIDATE_SWITCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 moduleId = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            BOOLEAN valid = NT_SUCCESS(HicTimingValidateSwitchIntegrity(moduleId));
            *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer = valid;
            info = sizeof(BOOLEAN);
            break;
        }
        // --- Sprint 18: Side-Channel Hardening & Hardware Blinding IOCTLs ---
        case IOCTL_HV_CRYPTO_ENCRYPT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT8)*32 + sizeof(UINT8)*12 + sizeof(UINT32) || outL < sizeof(UINT8)*16) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Simplified: would need proper struct
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_CRYPTO_DECRYPT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT8)*32 + sizeof(UINT8)*12 + sizeof(UINT8)*16 + sizeof(UINT32) || outL < sizeof(UINT8)*16) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_CRYPTO_KEY_EXCHANGE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT8)*32 + sizeof(UINT8)*32 || outL < sizeof(UINT8)*32) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_CACHE_ISOLATION_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_CACHE_ISOLATION_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicCacheIsolationInit((PHIC_CACHE_ISOLATION_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) st = HicCacheIsolationConfigure();
            break;
        }
        case IOCTL_HV_CACHE_ISOLATION_FLUSH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicCacheIsolationFlushOnExit(*(PBOOLEAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_BRANCH_HARDENING_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_BRANCH_HARDENING_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicBranchHardeningInit((PHIC_BRANCH_HARDENING_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_BRANCH_HARDENING_SANITIZE: {
            st = HicBranchHardeningSanitize();
            break;
        }
        case IOCTL_HV_HARDWARE_BLIND_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_HARDWARE_BLIND_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHardwareBlindingInit((PHIC_HARDWARE_BLIND_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) st = HicHardwareBlindingConfigure();
            break;
        }
        case IOCTL_HV_HARDWARE_BLIND_ENABLE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32) + sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32* params = (UINT32*)irp->AssociatedIrp.SystemBuffer;
            st = HicHardwareBlindingEnableTarget((HIC_HARDWARE_BLIND_TARGET)params[0], (BOOLEAN)params[1]);
            break;
        }
        case IOCTL_HV_HARDWARE_BLIND_SET_VALUE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32) + sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32* params = (UINT32*)irp->AssociatedIrp.SystemBuffer;
            st = HicHardwareBlindingSetSpoofedValue((HIC_HARDWARE_BLIND_TARGET)params[0], params[1]);
            break;
        }
        case IOCTL_HV_ANTI_TIMING_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_ANTI_TIMING_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAntiTimingInit((PHIC_ANTI_TIMING_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_ANTI_TIMING_START: {
            st = HicAntiTimingStartSampling();
            break;
        }
        case IOCTL_HV_ANTI_TIMING_STOP: {
            HicAntiTimingStopSampling();
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_ANTI_TIMING_RECORD: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64) + sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64* params = (UINT64*)irp->AssociatedIrp.SystemBuffer;
            st = HicAntiTimingRecordLatency(params[0], (UINT32)params[1]);
            break;
        }
        case IOCTL_HV_ANTI_TIMING_DETECT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT32 count = 0;
            st = HicAntiTimingDetectAttacks(irp->AssociatedIrp.SystemBuffer, outL / 256, &count);
            break;
        }
        case IOCTL_HV_ANTI_TIMING_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAntiTimingGetStats(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_SIDECHANNEL_CONFIGURE_ALL: {
            st = HicSideChannelConfigureAll();
            break;
        }
        case IOCTL_HV_SIDECHANNEL_GET_STATUS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicSideChannelGetUnifiedStatus(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        // --- Sprint 19: Combat Engine & Deployment Hardening IOCTLs ---
        case IOCTL_HV_COMBAT_CONFIGURE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_COMBAT_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicCombatConfigure((PHIC_COMBAT_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_COMBAT_ADD_RULE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_COMBAT_RESPONSE_RULE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicCombatAddResponseRule((PHIC_COMBAT_RESPONSE_RULE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_COMBAT_ON_THREAT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < 64) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Simplified - would parse full threat event
            st = HicCombatOnThreatDetected(HIC_THREAT_SOURCE_MANUAL, HIC_THREAT_HIGH, 0, "Manual trigger");
            break;
        }
        case IOCTL_HV_COMBAT_GET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_COMBAT_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            *(PHIC_COMBAT_STATE)irp->AssociatedIrp.SystemBuffer = HicCombatGetState();
            info = sizeof(HIC_COMBAT_STATE);
            break;
        }
        case IOCTL_HV_COMBAT_LATENCY_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT64) + sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            UINT64* params = (UINT64*)irp->AssociatedIrp.SystemBuffer;
            st = HicCombatLatencyManagerUpdate(params[0], params[1]);
            break;
        }
        case IOCTL_HV_DEPLOY_GENERATE_SEED: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 64) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicDeployGenerateUniqueBuildSeed((CHAR*)irp->AssociatedIrp.SystemBuffer, outL);
            if (NT_SUCCESS(st)) info = 64;
            break;
        }
        case IOCTL_HV_DEPLOY_APPLY_OBFUSCATION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_DEPLOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicDeployApplyObfuscation(NULL, 0, (PHIC_DEPLOY_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_LOADER_ANTI_DEBUG: {
            st = HicLoaderAntiDebugInit();
            break;
        }
        case IOCTL_HV_BAREMETAL_HW_CHECK: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_HARDWARE_COMPAT_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicHardwareCompatibilityCheck((PHIC_HARDWARE_COMPAT_RESULT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_HARDWARE_COMPAT_RESULT);
            break;
        }
        case IOCTL_HV_BAREMETAL_BOOT_CHECK: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_BOOT_INTEGRITY_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicBootEnvironmentIntegrityCheck((PHIC_BOOT_INTEGRITY_RESULT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_BOOT_INTEGRITY_RESULT);
            break;
        }
        case IOCTL_HV_BAREMETAL_PREDEPLOY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 1024) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicBaremetalPreDeployCheck(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        // --- Sprint 20: Forensic Evasion & AI-Guided Combat IOCTLs ---
        case IOCTL_HV_FORENSICS_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_FORENSICS_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicForensicsInit((PHIC_FORENSICS_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_FORENSICS_SANITIZE: {
            st = HicForensicsSanitizeMissionBuffers();
            break;
        }
        case IOCTL_HV_FORENSICS_ENCRYPT_LOGS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_LOG_ENCRYPTION_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicForensicsEncryptLogs((PHIC_LOG_ENCRYPTION_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_FORENSICS_PROTECT_ARTIFACTS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_ARTIFACT_PROTECTION_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicForensicsProtectArtifacts((PHIC_ARTIFACT_PROTECTION_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_AI_COMBAT_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_AI_COMBAT_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatInit((PHIC_AI_COMBAT_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_AI_COMBAT_PREDICT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_THREAT_PREDICTION_INPUT) || outL < sizeof(HIC_THREAT_PREDICTION_OUTPUT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatPredictThreat((PHIC_THREAT_PREDICTION_INPUT)irp->AssociatedIrp.SystemBuffer, (PHIC_THREAT_PREDICTION_OUTPUT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_THREAT_PREDICTION_OUTPUT);
            break;
        }
        case IOCTL_HV_AI_COMBAT_SELECT_RESPONSE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HIC_RESPONSE_SELECTION_INPUT) || outL < sizeof(HIC_RESPONSE_SELECTION_OUTPUT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatSelectResponse((PHIC_RESPONSE_SELECTION_INPUT)irp->AssociatedIrp.SystemBuffer, (PHIC_RESPONSE_SELECTION_OUTPUT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(HIC_RESPONSE_SELECTION_OUTPUT);
            break;
        }
        case IOCTL_HV_AI_COMBAT_ROTATE_IDENTITY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HIC_IDENTITY_ROTATION_PLAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatRotateIdentity((PHIC_IDENTITY_ROTATION_PLAN)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_AI_COMBAT_VALIDATE_IDENTITY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatValidateIdentityConsistency(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_AI_COMBAT_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < 256) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = HicAICombatGetPredictionStats(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_AI_COMBAT_SET_CALLBACK: {
            st = HicAICombatSetThreatCallback(NULL, NULL);
            break;
        }
        // --- Sprint 22: Validation Suite IOCTLs (Profiling + Stress + Stealth Audit) ---
        case IOCTL_HV_VALIDATION_RUN: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(HV_VALIDATION_CONFIG) || outL < sizeof(HV_VALIDATION_REPORT)) { 
                st = STATUS_BUFFER_TOO_SMALL; break; 
            }
            PHV_VALIDATION_CONFIG config = (PHV_VALIDATION_CONFIG)irp->AssociatedIrp.SystemBuffer;
            PHV_VALIDATION_REPORT report = (PHV_VALIDATION_REPORT)irp->AssociatedIrp.SystemBuffer;
            st = Sprint22RunValidationSuite(config->JitterThresholdUs, 
                                          &report->StressResults, sizeof(report->StressResults),
                                          &report->StealthResults, sizeof(report->StealthResults));
            if (NT_SUCCESS(st)) info = sizeof(HV_VALIDATION_REPORT);
            break;
        }
        case IOCTL_HV_VALIDATION_GET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_VALIDATION_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Return last validation results
            Sprint22GetLastValidationReport((PHV_VALIDATION_REPORT)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_VALIDATION_REPORT);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_PROFILE_START: {
            st = ProfileEngineInitialize();
            break;
        }
        case IOCTL_HV_PROFILE_STOP: {
            ProfileEngineCleanup();
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_PROFILE_GET_REPORT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(PROFILE_REPORT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = ProfileEngineGetReport((PPROFILE_REPORT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(PROFILE_REPORT);
            break;
        }
        case IOCTL_HV_STEALTH_AUDIT_RUN: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(STEALTH_AUDIT_RESULTS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = StealthAuditInitialize();
            if (NT_SUCCESS(st)) {
                STEALTH_AUDIT_RESULTS results;
                st = StealthAuditRunFull(&results);
                if (NT_SUCCESS(st)) {
                    RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, &results, sizeof(results));
                    info = sizeof(STEALTH_AUDIT_RESULTS);
                }
                StealthAuditCleanup();
            }
            break;
        }
        case IOCTL_HV_STEALTH_AUDIT_GET_REPORT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(STEALTH_AUDIT_RESULTS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            StealthAuditGetLastReport((PSTEALTH_AUDIT_RESULTS)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(STEALTH_AUDIT_RESULTS);
            st = STATUS_SUCCESS;
            break;
        }
        // --- Sprint 23: Policy Engine IOCTLs ---
        case IOCTL_HV_POLICY_GET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_ENGINE_CONTEXT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineGetState(irp->AssociatedIrp.SystemBuffer, outL, &info);
            break;
        }
        case IOCTL_HV_POLICY_SET_PROFILE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_OPERATIONAL_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            POLICY_OPERATIONAL_PROFILE profile = *(PPOLICY_OPERATIONAL_PROFILE)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineSetActiveProfile(profile, TRUE);
            break;
        }
        case IOCTL_HV_POLICY_GET_PROFILE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_OPERATIONAL_PROFILE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            *(PPOLICY_OPERATIONAL_PROFILE)irp->AssociatedIrp.SystemBuffer = PolicyEngineGetProfile();
            info = sizeof(POLICY_OPERATIONAL_PROFILE);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_POLICY_SET_THRESHOLDS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_DYNAMIC_THRESHOLDS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineUpdateThresholds((PPOLICY_DYNAMIC_THRESHOLDS)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_POLICY_GET_THRESHOLDS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_DYNAMIC_THRESHOLDS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineGetThresholds((PPOLICY_DYNAMIC_THRESHOLDS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_DYNAMIC_THRESHOLDS);
            break;
        }
        case IOCTL_HV_POLICY_GET_HISTORY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_DECISION_RECORD) * POLICY_HISTORY_SIZE) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PPOLICY_DECISION_RECORD records = (PPOLICY_DECISION_RECORD)irp->AssociatedIrp.SystemBuffer;
            UINT32 count = 0;
            st = PolicyEngineGetDecisionHistory(&records, &count);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_DECISION_RECORD) * count;
            break;
        }
        case IOCTL_HV_POLICY_SET_AUTO_MODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN autoMode = *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer;
            KIRQL oldIrql;
            KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
            g_PolicyContext.AutoMode = autoMode;
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_POLICY_GET_DECISIONS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HIC_POLICY_DECISION)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            HIC_POLICY_DECISION* decision = (HIC_POLICY_DECISION*)irp->AssociatedIrp.SystemBuffer;
            KIRQL oldIrql;
            KeAcquireSpinLock(&g_PolicyContext.Lock, &oldIrql);
            *decision = g_PolicyContext.LastDecision;
            KeReleaseSpinLock(&g_PolicyContext.Lock, oldIrql);
            info = sizeof(HIC_POLICY_DECISION);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_POLICY_RECALIBRATE: {
            st = PolicyEngineRecalibrateThresholds();
            break;
        }
        case IOCTL_HV_POLICY_SET_THROTTLE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_THROTTLE_RULE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineRegisterThrottleRule((PPOLICY_THROTTLE_RULE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_POLICY_GET_THROTTLE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(POLICY_THROTTLE_TARGET) || outL < sizeof(UINT32) * 2) { st = STATUS_BUFFER_TOO_SMALL; break; }
            POLICY_THROTTLE_TARGET target = *(PPOLICY_THROTTLE_TARGET)irp->AssociatedIrp.SystemBuffer;
            PUINT32 outData = (PUINT32)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineGetThrottleState(target, &outData[0], &outData[1]);
            if (NT_SUCCESS(st)) info = sizeof(UINT32) * 2;
            break;
        }
        // --- Sprint 24: Decision Hysteresis & Hardened Command Path ---
        case IOCTL_HV_POLICY_GET_SMOOTHED_METRICS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(UINT64) * 5) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PUINT64 outData = (PUINT64)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineGetSmoothedMetrics(&outData[0], &outData[1], &outData[2], &outData[3], &outData[4]);
            if (NT_SUCCESS(st)) info = sizeof(UINT64) * 5;
            break;
        }
        case IOCTL_HV_POLICY_GET_HYSTERESIS_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_HYSTERESIS_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineGetHysteresisState((PPOLICY_HYSTERESIS_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_HYSTERESIS_STATE);
            break;
        }
        case IOCTL_HV_POLICY_SET_HYSTERESIS_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_HYSTERESIS_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PPOLICY_HYSTERESIS_CONFIG config = (PPOLICY_HYSTERESIS_CONFIG)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineSetHysteresisConfig(config->ProfileId, config->MinDwellTimeMs,
                                                config->UpgradeHysteresisPct, config->DowngradeHysteresisPct,
                                                config->UpgradeTimeWindowMs, config->DowngradeTimeWindowMs);
            break;
        }
        case IOCTL_HV_POLICY_GET_STABILITY_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(POLICY_STABILITY_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineGetStabilityState((PPOLICY_STABILITY_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_STABILITY_STATE);
            break;
        }
        case IOCTL_HV_POLICY_ENTER_SAFE_MODE: {
            PolicyEngineEnterSafeMode();
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HV_POLICY_EXIT_SAFE_MODE: {
            st = PolicyEngineExitSafeMode();
            break;
        }
        case IOCTL_HV_POLICY_VERIFY_COMMAND: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(POLICY_SIGNED_COMMAND) || outL < sizeof(POLICY_COMMAND_VERIFY_RESULT)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            st = PolicyEngineVerifyCommand((PPOLICY_SIGNED_COMMAND)irp->AssociatedIrp.SystemBuffer,
                                          (PPOLICY_COMMAND_VERIFY_RESULT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_COMMAND_VERIFY_RESULT);
            break;
        }
        case IOCTL_HV_POLICY_EXECUTE_COMMAND: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_SIGNED_COMMAND)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = PolicyEngineExecuteVerifiedCommand((PPOLICY_SIGNED_COMMAND)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_POLICY_SIGN_COMMAND: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(POLICY_COMMAND_SIGN_REQUEST) || outL < sizeof(POLICY_SIGNED_COMMAND)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            PPOLICY_COMMAND_SIGN_REQUEST req = (PPOLICY_COMMAND_SIGN_REQUEST)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineSignCommand(req->Type, req->Payload, req->PayloadSize,
                                        (PPOLICY_SIGNED_COMMAND)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(POLICY_SIGNED_COMMAND);
            break;
        }
        case IOCTL_HV_POLICY_ENABLE_TUNNEL: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN enable = *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer;
            st = PolicyEngineEnableCommandTunnel(enable);
            break;
        }
        case IOCTL_HV_POLICY_ENABLE_LOGGING: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            UINT8* key = inL >= POLICY_LOG_ENCRYPTION_KEY_SIZE ? (UINT8*)irp->AssociatedIrp.SystemBuffer : NULL;
            st = PolicyEngineEnableDecisionLogging(TRUE, key);
            break;
        }
        case IOCTL_HV_POLICY_GET_DECISION_LOG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(POLICY_DECISION_LOG_ENTRY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            UINT32 maxEntries = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            PPOLICY_DECISION_LOG_ENTRY entries = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                                 sizeof(POLICY_DECISION_LOG_ENTRY) * maxEntries,
                                                                 HV_TAG_POLICY_LOG);
            if (!entries) { st = STATUS_INSUFFICIENT_RESOURCES; break; }
            UINT32 count = 0;
            st = PolicyEngineGetDecisionLog(entries, maxEntries, &count);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, entries, sizeof(POLICY_DECISION_LOG_ENTRY) * count);
                info = sizeof(POLICY_DECISION_LOG_ENTRY) * count;
            }
            ExFreePoolWithTag(entries, HV_TAG_POLICY_LOG);
            break;
        }
        case IOCTL_HV_POLICY_CLEAR_LOG: {
            st = PolicyEngineClearDecisionLog();
            break;
        }
        // --- Sprint 26: Instinctive Survival & Autonomous Threat Mitigation ---
        case IOCTL_HV_INSTINCT_GET_ASSESSMENT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_DANGER_ASSESSMENT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetAssessment((PINSTINCT_DANGER_ASSESSMENT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_DANGER_ASSESSMENT);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_DANGER_HISTORY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(UINT32) || outL < sizeof(INSTINCT_DANGER_EVENT) * 100) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Not fully implemented yet
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_INSTINCT_REGISTER_REFLEX: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_REFLEX_RULE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineRegisterReflex((PINSTINCT_REFLEX_RULE)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_EXECUTE_REFLEX: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_REFLEX_ACTION)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineExecuteReflex((PINSTINCT_REFLEX_ACTION)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_AMR_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_AMR_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetAmrConfig((PINSTINCT_AMR_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_AMR_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_AMR_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetAmrState((PINSTINCT_AMR_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_AMR_STATE);
            break;
        }
        case IOCTL_HV_INSTINCT_CONFIGURE_DECOY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_DECOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineConfigureDecoy((PINSTINCT_DECOY_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GENERATE_DECOY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_DECOY_GEN_REQUEST)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGenerateDecoy((PINSTINCT_DECOY_GEN_REQUEST)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_DANGER: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_DANGER_ASSESSMENT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetDangerLevel((PINSTINCT_DANGER_ASSESSMENT)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_ENGINE_CONTEXT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetState((PINSTINCT_ENGINE_CONTEXT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_ENGINE_CONTEXT);
            break;
        }
        case IOCTL_HV_INSTINCT_ENABLE_REFLEX: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN enable = *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer;
            st = InstinctEngineEnableReflexMode(enable);
            break;
        }
        case IOCTL_HV_INSTINCT_TRIGGER_HEALING: {
            st = InstinctEngineTriggerSelfHealing();
            break;
        }
        case IOCTL_HV_INSTINCT_AUTO_CALIBRATE: {
            st = InstinctEngineAutoCalibrate();
            break;
        }
        case IOCTL_HV_INSTINCT_GET_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_ENGINE_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetStats((PINSTINCT_ENGINE_STATS)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_ENGINE_STATS);
            break;
        }
        case IOCTL_HV_INSTINCT_CHECK_MISSION_MISMATCH: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(POLICY_MISSION_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            POLICY_MISSION_STATE clientMission = *(PPOLICY_MISSION_STATE)irp->AssociatedIrp.SystemBuffer;
            st = InstinctEngineCheckMissionMismatch(clientMission);
            break;
        }
        // --- Sprint 27: Feedback Regulation & Hysteresis Stabilization ---
        case IOCTL_HV_INSTINCT_SET_DAMPING_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_DAMPING_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PINSTINCT_DAMPING_CONFIG config = (PINSTINCT_DAMPING_CONFIG)irp->AssociatedIrp.SystemBuffer;
            // Need FromLevel and ToLevel - for now use current and target
            st = InstinctEngineSetDampingConfig(config, INSTINCT_DANGER_LOW, INSTINCT_DANGER_CRITICAL);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_DAMPING_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_DAMPING_STATE_DATA)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetDampingState((PINSTINCT_DAMPING_STATE_DATA)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_DAMPING_STATE_DATA);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_PROPORTIONALITY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_PROPORTIONALITY_MAP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetProportionalityMap((PINSTINCT_PROPORTIONALITY_MAP)irp->AssociatedIrp.SystemBuffer, INSTINCT_DANGER_CRITICAL);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_PROPORTIONALITY: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_PROPORTIONALITY_MAP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetProportionalityMap(INSTINCT_DANGER_CRITICAL, (PINSTINCT_PROPORTIONALITY_MAP)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_PROPORTIONALITY_MAP);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_COOLDOWN_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_COOLDOWN_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetCooldownConfig((PINSTINCT_COOLDOWN_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_COOLDOWN_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_COOLDOWN_STATE) * INSTINCT_MAX_COOLDOWN_TYPES) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PINSTINCT_COOLDOWN_STATE states = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(INSTINCT_COOLDOWN_STATE) * INSTINCT_MAX_COOLDOWN_TYPES, HV_TAG_INSTINCT);
            if (!states) { st = STATUS_INSUFFICIENT_RESOURCES; break; }
            UINT32 count = 0;
            st = InstinctEngineGetCooldownState(&states, &count);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, states, sizeof(INSTINCT_COOLDOWN_STATE) * count);
                info = sizeof(INSTINCT_COOLDOWN_STATE) * count;
            }
            ExFreePoolWithTag(states, HV_TAG_INSTINCT);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_AOG_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_AOG_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetAogConfig((PINSTINCT_AOG_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_AOG_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_AOG_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetAogState((PINSTINCT_AOG_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_AOG_STATE);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_BUDGET_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_BUDGET_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetBudgetConfig((PINSTINCT_BUDGET_CONFIG)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_BUDGET_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_BUDGET_STATE) * INSTINCT_MAX_BUDGET_CATEGORIES) { st = STATUS_BUFFER_TOO_SMALL; break; }
            PINSTINCT_BUDGET_STATE states = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(INSTINCT_BUDGET_STATE) * INSTINCT_MAX_BUDGET_CATEGORIES, HV_TAG_INSTINCT);
            if (!states) { st = STATUS_INSUFFICIENT_RESOURCES; break; }
            UINT32 count = 0;
            st = InstinctEngineGetBudgetState(&states, &count);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, states, sizeof(INSTINCT_BUDGET_STATE) * count);
                info = sizeof(INSTINCT_BUDGET_STATE) * count;
            }
            ExFreePoolWithTag(states, HV_TAG_INSTINCT);
            break;
        }
        case IOCTL_HV_INSTINCT_SHADOW_TEST: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (inL < sizeof(INSTINCT_SHADOW_TEST_REQUEST) || outL < sizeof(INSTINCT_SHADOW_TEST_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineRunShadowTest((PINSTINCT_SHADOW_TEST_REQUEST)irp->AssociatedIrp.SystemBuffer, (PINSTINCT_SHADOW_TEST_RESULT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_SHADOW_TEST_RESULT);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_SHADOW_RESULT: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_SHADOW_TEST_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetShadowResult((PINSTINCT_SHADOW_TEST_RESULT)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_SHADOW_TEST_RESULT);
            break;
        }
        case IOCTL_HV_INSTINCT_SET_TELEMETRY_FILTER: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(INSTINCT_TELEMETRY_FILTER_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineSetTelemetryFilter((PINSTINCT_TELEMETRY_FILTER_CONFIG)irp->AssociatedIrp.SystemBuffer, 0);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_TELEMETRY_FILTER: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_TELEMETRY_FILTER_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetTelemetryFilter(0, (PINSTINCT_TELEMETRY_FILTER_CONFIG)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_TELEMETRY_FILTER_CONFIG);
            break;
        }
        case IOCTL_HV_INSTINCT_ENABLE_SHADOW_MODE: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(BOOLEAN)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            BOOLEAN enable = *(PBOOLEAN)irp->AssociatedIrp.SystemBuffer;
            st = InstinctEngineEnableShadowMode(enable);
            break;
        }
        case IOCTL_HV_INSTINCT_GET_REGULATION_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(INSTINCT_REGULATION_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = InstinctEngineGetRegulationState((PINSTINCT_REGULATION_STATE)irp->AssociatedIrp.SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(INSTINCT_REGULATION_STATE);
            break;
        }
        // Sprint 28: Tactical Response Module IOCTLs
        case IOCTL_HV_TACTICAL_SET_SCANNER_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HV_SCANNER_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalScannerConfigure((const HV_SCANNER_CONFIG*)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_GET_SCANNER_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_SCANNER_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalScannerGetState((PHV_SCANNER_STATE)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_SCANNER_STATE);
            break;
        }
        case IOCTL_HV_TACTICAL_ADD_FINGERPRINT: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HV_THREAT_FINGERPRINT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalFingerprintAdd((const HV_THREAT_FINGERPRINT*)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_GET_FINGERPRINT_MATCH: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_FINGERPRINT_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalFingerprintGetState((PHV_FINGERPRINT_STATE)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_FINGERPRINT_STATE);
            break;
        }
        case IOCTL_HV_TACTICAL_SET_STAGE_CONFIG: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HV_STAGE_TRANSITION_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalStageConfigure((const HV_STAGE_TRANSITION_CONFIG*)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_GET_STAGE_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_STAGE_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalStageGetState((PHV_STAGE_STATE)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_STAGE_STATE);
            break;
        }
        case IOCTL_HV_TACTICAL_STAGE_TRANSITION: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalStageForceTransition(*(PUINT32)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_DEPLOY_DECOYS: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HV_DECOY_CONFIG)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalDecoyDeploy((const HV_DECOY_CONFIG*)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_GET_DECOY_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_DECOY_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalDecoyGetState((PHV_DECOY_STATE)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_DECOY_STATE);
            break;
        }
        case IOCTL_HV_TACTICAL_FASTPATH_CMD: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(HV_FASTPATH_CMD)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = TacticalFastPathSubmit((const HV_FASTPATH_CMD*)irp->AssociatedIrp.SystemBuffer);
            break;
        }
        case IOCTL_HV_TACTICAL_GET_FASTPATH_STATS: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_FASTPATH_STATS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalFastPathGetStats((PHV_FASTPATH_STATS)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_FASTPATH_STATS);
            break;
        }
        case IOCTL_HV_TACTICAL_SET_PRIORITY_MAP: {
            // Not implemented yet
            st = STATUS_NOT_IMPLEMENTED;
            break;
        }
        case IOCTL_HV_TACTICAL_GET_TACTICAL_STATE: {
            ULONG outL = sp->Parameters.DeviceIoControl.OutputBufferLength;
            if (outL < sizeof(HV_TACTICAL_STATE)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            TacticalGetFullState((PHV_TACTICAL_STATE)irp->AssociatedIrp.SystemBuffer);
            info = sizeof(HV_TACTICAL_STATE);
            break;
        }
        case IOCTL_HV_TACTICAL_INJECT_ANOMALY: {
            ULONG inL = sp->Parameters.DeviceIoControl.InputBufferLength;
            if (inL < sizeof(UINT32) + sizeof(UINT64)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            // Input: UINT32 anomalyType, UINT64 value
            UINT32 anomalyType = *(PUINT32)irp->AssociatedIrp.SystemBuffer;
            UINT64 value = *(PUINT64)((PUINT8)irp->AssociatedIrp.SystemBuffer + sizeof(UINT32));
            st = TacticalInjectAnomaly(anomalyType, value);
            break;
        }
        default:
            st = STATUS_INVALID_DEVICE_REQUEST;
    }
    return HvComplete(irp, st, info);
}

static VOID HvUnload(PDRIVER_OBJECT drv)
{
    UNREFERENCED_PARAMETER(drv);
    // Trava de unload: HvStop é síncrono (GuestCount==0 ao retornar).
    if (g_Hv.State == HvStateOn)
        (VOID)HvStop();
    if (g_SymLink.Buffer) {
        IoDeleteSymbolicLink(&g_SymLink);
        ExFreePoolWithTag(g_SymLink.Buffer, HV_TAG_LINK);
    }
    if (g_Cdo) IoDeleteDevice(g_Cdo);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(reg);

    drv->MajorFunction[IRP_MJ_CREATE]         = HvCreateClose;
    drv->MajorFunction[IRP_MJ_CLOSE]          = HvCreateClose;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HvDeviceControl;
    drv->DriverUnload                         = HvUnload;

    UNICODE_STRING name, link;
    RtlInitUnicodeString(&name, L"\\Device\\HvCoreCtl");
    RtlInitUnicodeString(&link, L"\\DosDevices\\HvCoreCtl");
    NTSTATUS st = IoCreateDeviceSecure(
        drv, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE,
        &SDDL_DEVOBJ_SYS_ALL_ADM_ALL, &GUID_DEVCLASS_HVCORE, &g_Cdo);
    if (!NT_SUCCESS(st)) return st;

    g_Cdo->Flags &= ~DO_DEVICE_INITIALIZING;
    g_SymLink.MaximumLength = link.Length + sizeof(WCHAR);
    g_SymLink.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       g_SymLink.MaximumLength, HV_TAG_LINK);
    if (!g_SymLink.Buffer) {
        IoDeleteDevice(g_Cdo);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyUnicodeString(&g_SymLink, &link);
    st = IoCreateSymbolicLink(&g_SymLink, &name);
    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(g_SymLink.Buffer, HV_TAG_LINK);
        g_SymLink.Buffer = NULL;
        IoDeleteDevice(g_Cdo);
    }

    // Auto-armar trap SMBIOS READ_INTERCEPT no DriverEntry (BOOT_START)
    // O hypervisor ainda não está ON (VMXON), mas a região é registrada
    // para ser ativada quando HvStart() for chamado.
    // Nota: HvMmioTrapSet requer o NPT ativo, então armamos lazy no HvStart.
    // Aqui apenas registramos a intenção via variável global.
    KdPrint(("HvCore: DriverEntry concluido. SMBIOS trap sera armado no HvStart.\n"));

    return st;
}
