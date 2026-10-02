#ifndef NS_CONTROL_H
#define NS_CONTROL_H

/* Include ndis.h (kernel) or windows.h/winioctl.h (user mode) first. */
#define NS_DEVICE_NAME L"\\Device\\NetSpoof"
#define NS_SYMBOLIC_NAME L"\\DosDevices\\NetSpoof"
#define NS_WIN32_NAME L"\\\\.\\NetSpoof"

/* Keep the existing PING wire value; the device DACL restricts all opens. */
#define NS_IOCTL_PING CTL_CODE(FILE_DEVICE_UNKNOWN, 0x921, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NS_IOCTL_CONTROL_STATUS CTL_CODE(FILE_DEVICE_UNKNOWN, 0x922, METHOD_BUFFERED, FILE_READ_DATA)
#define NS_IOCTL_PHYSCAN CTL_CODE(FILE_DEVICE_UNKNOWN, 0x917, METHOD_BUFFERED, FILE_READ_DATA)
#define NS_IOCTL_PHYREAD CTL_CODE(FILE_DEVICE_UNKNOWN, 0x918, METHOD_BUFFERED, FILE_READ_DATA)
#define NS_IOCTL_PHYWRITE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x91D, METHOD_BUFFERED, FILE_WRITE_DATA)
#define NS_PING_MAGIC 0xCAFEBABEu
#define NS_CONTROL_VERSION 1u

typedef struct _NS_CONTROL_STATUS {
    ULONG Size;
    ULONG Version;
    ULONG AttachedModules;
    ULONG AttachTotal;
    ULONG DetachTotal;
    ULONG Reserved[3];
} NS_CONTROL_STATUS;

#endif
