#pragma once

// Hv-1 + M + O — Vanguard Edition
// API pública kernel/user para os produtos M (anti-cheat killer) e O (cheat engine).

#if defined(_NTDDK_)
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#endif

#define MO_VANGUARD_DEVICE_NAME   L"\\Device\\HvCoreR15"
#define MO_VANGUARD_SYMLINK_NAME  L"\\??\\MoVanguard"

// IOCTls base — mantido dentro do campo Function de 12 bits (0-0xFFF).
// HVLAB ocupa 0x800-0x8?? e 0xB98-0xBB2; usamos 0xC00-0xCFF.
#define MO_IOCTL_BASE               0xC00

// Magic de autenticacao de request MO: primeiro ULONG de TODA struct de
// request. Verificado fail-fast pelos handlers e pelo gate do hook (faixa
// 0xC00-0xC3F). Valor 0x4D4F5631 little-endian.
#define MO_REQUEST_MAGIC            0x4D4F5631UL

#define MO_IOCTL_PING               CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x00, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_KILLER_STATUS      CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_KILLER_NEUTRALIZE  CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_CHEAT_ATTACH       CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x10, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_CHEAT_READ         CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x11, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_CHEAT_WRITE        CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x12, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_CHEAT_SCAN         CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x13, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MO_IOCTL_CHEAT_PROTECT      CTL_CODE(FILE_DEVICE_UNKNOWN, MO_IOCTL_BASE + 0x14, METHOD_BUFFERED, FILE_ANY_ACCESS)

// Bit 31 de MO_PING_RESPONSE.Flags: resposta veio do modulo M+O (marcador de
// canal). Permite ao cliente validar o canal stealth via \\.\Null (que abre
// mesmo sem o hook instalado e completaria o IOCTL sem escrever nada).
#define MO_PING_FLAG_CHANNEL_MARKER 0x80000000UL

typedef enum _MO_STATUS {
    MoSuccess = 0,
    MoErrorGeneric = 1,
    MoErrorNotInitialized = 2,
    MoErrorInvalidParameter = 3,
    MoErrorAccessDenied = 4,
    MoErrorTargetNotFound = 5,
    MoErrorAlreadyActive = 6,
    MoErrorNotImplemented = 7,
} MO_STATUS;

typedef enum _MO_AC_TARGET {
    MoAcVanguard = 0,
    MoAcEasyAntiCheat = 1,
    MoAcBattlEye = 2,
    MoAcXigncode3 = 3,
    MoAcGameGuard = 4,
    MoAcAce = 5,
    MoAcNcGuard = 6,
} MO_AC_TARGET;

typedef struct _MO_PING_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG Version;
} MO_PING_REQUEST, *PMO_PING_REQUEST;

typedef struct _MO_PING_RESPONSE {
    ULONG Status;
    ULONG Flags;
    UINT64 DriverBase;
    UINT64 HypervisorActive;
} MO_PING_RESPONSE, *PMO_PING_RESPONSE;

typedef struct _MO_KILLER_STATUS_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG Target;     // MO_AC_TARGET
} MO_KILLER_STATUS_REQUEST, *PMO_KILLER_STATUS_REQUEST;

typedef struct _MO_KILLER_STATUS_RESPONSE {
    ULONG Status;
    ULONG Detected;        // 1 se driver/serviço do AC encontrado
    ULONG DriverLoaded;
    ULONG ServiceRunning;
    UINT64 DriverBase;
    UINT64 DriverSize;
    ULONG CallbackCount;       // total notify-routine callbacks do alvo
    ULONG ObCallbackCount;     // total OB callbacks do alvo (process + thread)
    ULONG HookCount;
    ULONG DetectionFlagsSnapshot;  // se legível
    UINT64 DriverEntryPoint;
    UINT64 TextSectionVa;
    ULONG TextSectionSize;
    UINT64 DataSectionVa;
    ULONG DataSectionSize;
} MO_KILLER_STATUS_RESPONSE, *PMO_KILLER_STATUS_RESPONSE;

// Flags de MO_KILLER_NEUTRALIZE_REQUEST.Flags:
// bit0 (0x1) = desabilitar notify routines (arrays Psp*)
// bit1 (0x2) = shield de handles (OB callbacks, OBJECT_TYPE.CallbackList)
// bit2 (0x4) = interceptar comunicacao do driver (nao implementado)
// bit3 (0x8) = ARM: sem este bit a operacao e dry-run (resolve + conta,
//              zero escrita); remocao real somente com ARM explicito (v0.32).
// bit4 (0x10)= alvo explicito: TargetBase/TargetSize do request em vez de
//              detectar o vgk (validacao ARM com driver dummy, sem Vanguard).
#define MO_KILLER_NEUTRALIZE_FLAG_DISABLE_CALLBACKS 0x1
#define MO_KILLER_NEUTRALIZE_FLAG_SHIELD_HANDLES    0x2
#define MO_KILLER_NEUTRALIZE_FLAG_INTERCEPT_COMM    0x4
#define MO_KILLER_NEUTRALIZE_FLAG_ARM               0x8
#define MO_KILLER_NEUTRALIZE_FLAG_EXPLICIT_TARGET   0x10

typedef struct _MO_KILLER_NEUTRALIZE_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG Target;
    ULONG Flags;      // MO_KILLER_NEUTRALIZE_FLAG_*
    UINT64 TargetBase;   // com FLAG_EXPLICIT_TARGET (deve ser modulo kernel carregado)
    UINT64 TargetSize;
} MO_KILLER_NEUTRALIZE_REQUEST, *PMO_KILLER_NEUTRALIZE_REQUEST;

typedef struct _MO_KILLER_NEUTRALIZE_RESPONSE {
    ULONG Status;
    ULONG ActionsTaken;
    ULONG ActionsFailed;
    ULONG DetectedCount;   // callbacks do alvo detectados (dry-run e arm) — v0.32
} MO_KILLER_NEUTRALIZE_RESPONSE, *PMO_KILLER_NEUTRALIZE_RESPONSE;

typedef struct _MO_CHEAT_ATTACH_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG ProcessId;
    ULONG Flags;
} MO_CHEAT_ATTACH_REQUEST, *PMO_CHEAT_ATTACH_REQUEST;

typedef struct _MO_CHEAT_ATTACH_RESPONSE {
    ULONG Status;
    UINT64 Cr3;
    UINT64 Peb;
    UINT64 BaseAddress;
    UINT64 BaseSize;
    ULONG ErrorInfo;   // NTSTATUS bruto da operação interna (debug)
} MO_CHEAT_ATTACH_RESPONSE, *PMO_CHEAT_ATTACH_RESPONSE;

typedef struct _MO_CHEAT_RW_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG ProcessId;
    UINT64 Address;    // VA no processo alvo
    ULONG Size;
    UCHAR Data[1];     // variável
} MO_CHEAT_RW_REQUEST, *PMO_CHEAT_RW_REQUEST;

typedef struct _MO_CHEAT_RW_RESPONSE {
    ULONG Status;
    ULONG Transferred;
    UCHAR Data[1];     // variável
} MO_CHEAT_RW_RESPONSE, *PMO_CHEAT_RW_RESPONSE;

typedef struct _MO_CHEAT_SCAN_REQUEST {
    ULONG Magic;      // MO_REQUEST_MAGIC
    ULONG ProcessId;
    UINT64 StartVa;
    UINT64 EndVa;
    ULONG PatternLength;
    ULONG Flags;
    UCHAR Pattern[1];  // variável
} MO_CHEAT_SCAN_REQUEST, *PMO_CHEAT_SCAN_REQUEST;

typedef struct _MO_CHEAT_SCAN_RESULT {
    ULONG Status;
    ULONG MatchCount;
    UINT64 Matches[16];
} MO_CHEAT_SCAN_RESULT, *PMO_CHEAT_SCAN_RESULT;

#if defined(_NTDDK_)

// Entry point chamado pelo DriverEntry do HvCore_v2 quando MO_VANGUARD_ENABLE=1
NTSTATUS MoVanguardInitialize(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT HvDeviceObject);
VOID     MoVanguardCleanup(_In_ PDRIVER_OBJECT DriverObject);

// Dispatch interno
NTSTATUS MoVanguardDispatchIoctl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

// Canal stealth (INTERCEPT_COMM): hook de IRP_MJ_DEVICE_CONTROL em
// \Device\Null para servir IOCTLs MO_* quando o driver esta mapeado
// (KDU/kdmapper) e nao ha device proprio. Idempotente por instancia;
// duplo map encadeia handlers (resolve ate o dispatch real do Null).
// Faixa MO (0xC00-0xC3F) passa por gate de MO_REQUEST_MAGIC antes do
// roteamento; request sem magic cai no dispatch original do Null.
NTSTATUS MoStealthChannelInstall(VOID);
BOOLEAN  MoStealthChannelActive(VOID);

#endif // _KERNEL_MODE
