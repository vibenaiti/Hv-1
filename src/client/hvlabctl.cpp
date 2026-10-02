// ============================================================================
// hvlabctl.cpp — Lab-safe capability probe for HvCoreLab.sys
// ============================================================================
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../hvcore/inc/abi/hvlab_ioctl.h"

static const wchar_t* VendorName(UINT32 vendor)
{
    switch (vendor) {
    case HVLAB_VENDOR_INTEL: return L"Intel";
    case HVLAB_VENDOR_AMD:   return L"AMD";
    default:                 return L"Unknown";
    }
}

static const wchar_t* BackendName(UINT32 backend)
{
    switch (backend) {
    case HVLAB_BACKEND_VMX: return L"VMX";
    case HVLAB_BACKEND_SVM: return L"SVM";
    default:                return L"None";
    }
}

static HANDLE OpenDevice()
{
    return CreateFileW(
        HVLAB_DOS_PATH,
        GENERIC_READ,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
}

static int PrintStatus(HANDLE device)
{
    HVLAB_STATUS status{};
    DWORD returned = 0;
    if (!DeviceIoControl(device, HVLAB_IOCTL_STATUS, nullptr, 0,
                         &status, sizeof(status), &returned, nullptr)) {
        fwprintf(stderr, L"status failed: %lu\n", GetLastError());
        return 1;
    }

    wprintf(L"version=%u loaded=%u vendor=%ls processors=%u active=%u\n",
                 status.Version,
                 status.DriverLoaded,
                 VendorName(status.VirtualizationVendor),
                 status.ProcessorCount,
                 status.ActiveProcessorCount);
    wprintf(L"virtualization=%u nested_paging=%u backend=%ls\n",
                 status.VirtualizationSupported,
                 status.NestedPagingSupported,
                 BackendName(status.Backend));
    return 0;
}

static int PrintCpuid(HANDLE device, UINT32 leaf, UINT32 subleaf)
{
    HVLAB_CPUID_RESULT result{};
    DWORD returned = 0;
    result.Leaf = leaf;
    result.Subleaf = subleaf;

    if (!DeviceIoControl(device, HVLAB_IOCTL_CPUID,
                         &result, sizeof(result),
                         &result, sizeof(result), &returned, nullptr)) {
        fwprintf(stderr, L"cpuid failed: %lu\n", GetLastError());
        return 1;
    }

    wprintf(L"leaf=%08x subleaf=%08x eax=%08x ebx=%08x ecx=%08x edx=%08x\n",
                 result.Leaf, result.Subleaf, result.Eax, result.Ebx,
                 result.Ecx, result.Edx);
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    HANDLE device = OpenDevice();
    if (device == INVALID_HANDLE_VALUE) {
        fwprintf(stderr, L"open %ls failed: %lu\n", HVLAB_DOS_PATH, GetLastError());
        return 1;
    }

    int result;
    if (argc == 1 || _wcsicmp(argv[1], L"status") == 0) {
        result = PrintStatus(device);
    } else if (_wcsicmp(argv[1], L"cpuid") == 0) {
        wchar_t* end = nullptr;
        UINT32 leaf = argc >= 3 ? wcstoul(argv[2], &end, 0) : 1;
        UINT32 subleaf = argc >= 4 ? wcstoul(argv[3], &end, 0) : 0;
        result = PrintCpuid(device, leaf, subleaf);
    } else {
        fwprintf(stderr, L"usage: hvlabctl [status|cpuid [leaf [subleaf]]]\n");
        result = 2;
    }

    CloseHandle(device);
    return result;
}
