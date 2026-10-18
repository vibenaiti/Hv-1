#pragma once

// Headers internos dos módulos M+O

#include <ntddk.h>
#include "../inc/mo_vanguard.h"

// Submódulos
NTSTATUS MoKillerInitialize(VOID);
VOID     MoKillerCleanup(VOID);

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
