/* query_perm.c - Minimal user-mode OID query via NDISUIO
 * Build: build_test_query.bat
 * NDISUIO definitions included inline since header not in WDK
 */

#include <windows.h>
#include <ntddndis.h>
#include <stdio.h>

// NDISUIO definitions (from MSDN)
#define IOCTL_NDISUIO_BASE                 FILE_DEVICE_PHYSICAL_NETCARD
#define _NDISUIO_CTL_CODE(_Function, _Method, _Access) \
    CTL_CODE(IOCTL_NDISUIO_BASE, _Function, _Method, _Access)

#define IOCTL_NDISUIO_QUERY_BINDING \
    _NDISUIO_CTL_CODE(0x007, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)

#define IOCTL_NDISUIO_QUERY_OID_VALUE \
    _NDISUIO_CTL_CODE(0x006, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)

#define OID_802_3_PERMANENT_ADDRESS 0x01010101

typedef struct _NDISUIO_QUERY_BINDING {
    ULONG BindingIndex;
    ULONG DeviceNameOffset;
    ULONG DeviceNameLength;
    ULONG DeviceDescrOffset;
    ULONG DeviceDescrLength;
} NDISUIO_QUERY_BINDING, *PNDISUIO_QUERY_BINDING;

typedef struct _NDISUIO_QUERY_OID {
    ULONG Oid;
    PVOID Data;
    ULONG Length;
} NDISUIO_QUERY_OID, *PNDISUIO_QUERY_OID;

int wmain(int argc, wchar_t* argv[])
{
    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);

    HANDLE hNdisuio = CreateFileW(L"\\\\.\\NDISUIO",
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED, NULL);

    if (hNdisuio == INVALID_HANDLE_VALUE) {
        wprintf(L"CreateFile NDISUIO failed: %lu\n", GetLastError());
        return 1;
    }

    // Enumerate bindings to find our Realtek adapter
    DWORD bytesReturned = 0;
    NDISUIO_QUERY_BINDING binding = {0};
    WCHAR deviceName[256] = {0};
    HANDLE hAdapter = NULL;

    for (ULONG i = 0; ; i++) {
        binding.BindingIndex = i;
        if (!DeviceIoControl(hNdisuio, IOCTL_NDISUIO_QUERY_BINDING,
            &binding, sizeof(binding),
            &binding, sizeof(binding),
            &bytesReturned, NULL)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            wprintf(L"IOCTL_NDISUIO_QUERY_BINDING failed: %lu\n", GetLastError());
            break;
        }

        if (binding.DeviceNameLength > 0) {
            WCHAR* name = (WCHAR*)((BYTE*)&binding + binding.DeviceNameOffset);
            wprintf(L"Binding %u: %ws\n", i, name);

            // Look for Realtek or our known MAC pattern
            if (wcsstr(name, L"Realtek") || wcsstr(name, L"RTL8125") ||
                wcsstr(name, L"Ethernet")) {
                // Try to open this binding
                size_t len = binding.DeviceNameLength / sizeof(WCHAR);
                if (len < _countof(deviceName)) {
                    wcsncpy_s(deviceName, _countof(deviceName), name, len);
                    deviceName[len] = L'\0';
                    
                    hAdapter = CreateFileW(L"\\\\.\\NDISUIO",
                        GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED, NULL);
                    if (hAdapter != INVALID_HANDLE_VALUE) {
                        wprintf(L"Opened adapter: %ws\n", deviceName);
                        break;
                    }
                }
            }
        }
    }

    if (!hAdapter) {
        wprintf(L"Could not find/open Realtek adapter\n");
        CloseHandle(hNdisuio);
        return 1;
    }

    // Query OID_802_3_PERMANENT_ADDRESS
    UCHAR buffer[6] = {0};
    NDISUIO_QUERY_OID queryOid = {0};
    queryOid.Oid = OID_802_3_PERMANENT_ADDRESS;
    queryOid.Data = buffer;
    queryOid.Length = 6;

    if (DeviceIoControl(hAdapter, IOCTL_NDISUIO_QUERY_OID_VALUE,
        &queryOid, sizeof(queryOid),
        &queryOid, sizeof(queryOid),
        &bytesReturned, NULL)) {
        wprintf(L"PermanentAddress: %02X-%02X-%02X-%02X-%02X-%02X\n",
            buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5]);
    } else {
        wprintf(L"Query OID failed: %lu\n", GetLastError());
    }

    CloseHandle(hAdapter);
    CloseHandle(hNdisuio);
    return 0;
}
