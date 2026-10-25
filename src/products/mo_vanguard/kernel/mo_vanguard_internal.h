#pragma once

// Headers internos dos módulos M+O

#include <ntddk.h>
#include "../inc/mo_vanguard.h"

// Dispatch principal do HvCore (driver_phaseC.c) — o canal stealth
// (mo_vanguard.c) encaminha as ranges HVLAB/tactical/MO para ele.
NTSTATUS HvPhaseCDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);

// Submódulos
NTSTATUS MoKillerInitialize(_In_ PDEVICE_OBJECT HvDeviceObject);
VOID     MoKillerCleanup(VOID);

// Auto-neutralize Vanguard when vgk.sys is mapped (stealth load path).
VOID MoKillerAutoNeutralize(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo);

NTSTATUS MoCheatEngineInitialize(VOID);
VOID     MoCheatEngineCleanup(VOID);

NTSTATUS MoSecureChannelInitialize(VOID);
VOID     MoSecureChannelCleanup(VOID);

// Handlers de IOCTL
NTSTATUS MoHandlePing(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleKillerStatus(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleKillerNeutralize(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleCheatAttach(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleCheatRead(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleCheatWrite(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleCheatScan(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

NTSTATUS MoHandleCheatProtect(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info);

// v0.46b: drain do ring de conteudo do sniffer vgk (mo_ac_killer.c),
// chamado pelo watchdog thread do canal (PASSIVE).
VOID MoSniffDrainPending(VOID);

// v0.49 (T-M4): checagem do slot MajorFunction[14] do \Driver\vgk
// (RESTORE/SOBRESCRITA + re-arm). Chamado pelo watchdog thread.
ULONG MoVgkSniffWatchdogCheck(VOID);
