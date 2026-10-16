#ifndef MS_CONTROL_H
#define MS_CONTROL_H

/* Include ndis.h (kernel) or windows.h/winioctl.h (user mode) first. */
#define MS_DEVICE_NAME L"\\Device\\MacSpoof"
#define MS_SYMBOLIC_NAME L"\\DosDevices\\Global\\MacSpoof"
#define MS_WIN32_NAME L"\\\\.\\MacSpoof"

#define MS_IOCTL_PING          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA00, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MS_IOCTL_SET_MAC       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MS_IOCTL_ENABLE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MS_IOCTL_DISABLE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA03, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define MS_IOCTL_GET_STATUS    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA04, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define MS_PING_MAGIC 0xFEEDFACEu
#define MS_CONTROL_VERSION 1u

#define MS_MAC_ADDR_LEN 6
#define MS_MAC_STR_LEN 17  /* "XX-XX-XX-XX-XX-XX" + null */

typedef struct _MS_SET_MAC_INPUT {
    UCHAR MacAddress[MS_MAC_ADDR_LEN];
} MS_SET_MAC_INPUT, *PMS_SET_MAC_INPUT;

typedef struct _MS_ENABLE_INPUT {
    BOOLEAN Enable;
    UCHAR TargetAdapter[MS_MAC_ADDR_LEN];  /* Optional: filter by adapter MAC, 0 = all */
} MS_ENABLE_INPUT, *PMS_ENABLE_INPUT;

typedef struct _MS_STATUS_OUTPUT {
    ULONG Size;
    ULONG Version;
    BOOLEAN Enabled;
    BOOLEAN RegistryCallbackActive;
    BOOLEAN NdisHookActive;
    UCHAR SpoofedMac[MS_MAC_ADDR_LEN];
    UCHAR OriginalMac[MS_MAC_ADDR_LEN];
    ULONG InterceptCount;
    NTSTATUS RegistryCallbackStatus;
    ULONG CallbackCallCount;
    ULONG CallbackQueryCount;
    ULONG CallbackMatchCount;
    ULONG Reserved[2];
} MS_STATUS_OUTPUT, *PMS_STATUS_OUTPUT;

#endif