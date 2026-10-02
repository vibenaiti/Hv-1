// test_oid_user.cpp - User-mode OID query via NDISUIO to test P4 patch
// Build: cl /O2 /Wall test_oid_user.cpp /link setupapi.lib

#include <windows.h>
#include <ndis.h>
#include <ndisuio.h>
#include <setupapi.h>
#include <devguid.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "setupapi.lib")

#define OID_802_3_PERMANENT_ADDRESS 0x01010101

int main()
{
    HANDLE hNdisuio = CreateFileW(L"\\\\.\\NDISUIO",
        GENERIC_READ | GENERIC_WRITE,
        0, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
        NULL);

    if (hNdisuio == INVALID_HANDLE_VALUE) {
        printf("Failed to open NDISUIO: %lu\n", GetLastError());
        return 1;
    }

    // Find our adapter's device name
    HDEVINFO hDevInfo = SetupDiGetClassDevs(&GUID_DEVCLASS_NET, NULL, NULL, DIGCF_PRESENT);
    if (hDevInfo == INVALID_HANDLE_VALUE) {
        printf("SetupDiGetClassDevs failed: %lu\n", GetLastError());
        CloseHandle(hNdisuio);
        return 1;
    }

    SP_DEVINFO_DATA devInfo = {0};
    devInfo.cbSize = sizeof(devInfo);
    BOOL found = FALSE;
    WCHAR adapterName[256] = {0};

    for (DWORD i = 0; SetupDiEnumDeviceInfo(hDevInfo, i, &devInfo); i++) {
        WCHAR friendlyName[256] = {0};
        DWORD size = 0;
        if (SetupDiGetDeviceRegistryPropertyW(hDevInfo, &devInfo, SPDRP_FRIENDLYNAME, NULL, (PBYTE)friendlyName, sizeof(friendlyName), &size)) {
            if (wcsstr(friendlyName, L"Realtek") || wcsstr(friendlyName, L"Ethernet")) {
                // Get the device instance ID
                WCHAR instanceId[MAX_DEVICE_ID_LEN] = {0};
                if (CM_Get_Device_IDW(devInfo.DevInst, instanceId, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS) {
                    // Open the adapter via NDISUIO
                    HKEY hKey = NULL;
                    WCHAR keyPath[512];
                    swprintf_s(keyPath, L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}\\%04u", devInfo.DevInst); // approximate
                    // This is getting complex. Let's try a simpler approach.
                }
            }
        }
    }

    SetupDiDestroyDeviceInfoList(hDevInfo);

    // Simpler: use the known adapter name from the registry

    // The adapter name format is usually \\DEVICE\\{GUID}

    // For now, let's try to query using the device name we know from netstatus
    // The adapter is "Ethernet" with MAC 02-AC-3E-02-B6-50

    // Try to open the device by its symbolic link
    // We need to find the correct device name. Let's enumerate NDISUIO bindings.

    // Use IOCTL_NDISUIO_QUERY_BINDING to list bindings
    DWORD bytesReturned = 0;
    NDISUIO_QUERY_BINDING queryBinding = {0};
    queryBinding.BindingIndex = 0;

    while (DeviceIoControl(hNdisuio, IOCTL_NDISUIO_QUERY_BINDING,
        &queryBinding, sizeof(queryBinding),
        &queryBinding, sizeof(queryBinding),
        &bytesReturned, NULL)) {

        if (queryBinding.DeviceNameLength > 0) {
            WCHAR* deviceName = (WCHAR*)queryBinding.DeviceNameOffset;
            printf("Binding %u: %ws\n", queryBinding.BindingIndex, deviceName);

            // Check if this is our Realtek adapter
            if (wcsstr(deviceName, L"Realtek") || wcsstr(deviceName, L"RTL8125")) {
                // Found it - now open this binding
                NDISUIO_OPEN_DEVICE openDevice = {0};
                wcscpy_s(openDevice.DeviceName, _countof(openDevice.DeviceName), deviceName);
                openDevice.DeviceNameLength = (ULONG)(wcslen(deviceName) * sizeof(WCHAR));

                HANDLE hAdapter = CreateFileW(L"\\\\.\\NDISUIO",
                    GENERIC_READ | GENERIC_WRITE,
                    0, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
                    NULL);

                if (hAdapter != INVALID_HANDLE_VALUE) {
                    // Now send OID query
                    NDISUIO_QUERY_OID queryOid = {0};
                    queryOid.Oid = OID_802_3_PERMANENT_ADDRESS;
                    UCHAR buffer[6] = {0};
                    queryOid.Data = buffer;
                    queryOid.Length = 6;

                    if (DeviceIoControl(hAdapter, IOCTL_NDISUIO_QUERY_OID_VALUE,
                        &queryOid, sizeof(queryOid),
                        &queryOid, sizeof(queryOid),
                        &bytesReturned, NULL)) {
                        printf("PermanentAddress: %02X-%02X-%02X-%02X-%02X-%02X\n",
                            buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5]);
                    } else {
                        printf("Query OID failed: %lu\n", GetLastError());
                    }
                    CloseHandle(hAdapter);
                }
            }
        }
        queryBinding.BindingIndex++;
    }

    CloseHandle(hNdisuio);
    return 0;
}
