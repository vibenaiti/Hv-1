#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <cstring>

#include "../macspoof/ms_control.h"
#include "../netspoof/ns_control.h"

#define HIC_WIN32_NAME L"\\\\.\\HicComm"
#define IOCTL_HIC_GET_VERSION \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _HIC_VERSION_OUTPUT {
    UINT32 DriverVersionMajor;
    UINT32 DriverVersionMinor;
    UINT32 DriverVersionBuild;
    UINT32 ProtocolVersion;
    UINT64 BuildTimestamp;
    CHAR BuildInfo[128];
} HIC_VERSION_OUTPUT;

static bool ProbeHic()
{
    HANDLE device = CreateFileW(HIC_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        std::printf("HicComm open failed gle=%lu\n", GetLastError());
        return false;
    }
    HIC_VERSION_OUTPUT version = {};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(device, IOCTL_HIC_GET_VERSION, nullptr, 0,
                              &version, sizeof(version), &bytes, nullptr);
    CloseHandle(device);
    std::printf("HicComm version=%s %lu.%lu.%lu protocol=%lu bytes=%lu info=%s\n",
                ok ? "PASS" : "FAIL", version.DriverVersionMajor,
                version.DriverVersionMinor, version.DriverVersionBuild,
                version.ProtocolVersion, bytes, version.BuildInfo);
    return ok && bytes == sizeof(version) && version.DriverVersionMajor == 1 &&
           version.ProtocolVersion == 1;
}

static bool ProbeMac()
{
    HANDLE device = CreateFileW(MS_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        std::printf("MacSpoof open failed gle=%lu\n", GetLastError());
        return false;
    }
    ULONG magic = 0;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(device, MS_IOCTL_PING, nullptr, 0, &magic,
                              sizeof(magic), &bytes, nullptr);
    MS_STATUS_OUTPUT status = {};
    DWORD statusBytes = 0;
    BOOL statusOk = DeviceIoControl(device, MS_IOCTL_GET_STATUS, nullptr, 0,
                                    &status, sizeof(status), &statusBytes, nullptr);
    CloseHandle(device);
    std::printf("MacSpoof ping=%s magic=%08lX status=%s version=%lu ndis=%u\n",
                ok ? "PASS" : "FAIL", magic, statusOk ? "PASS" : "FAIL",
                status.Version, status.NdisHookActive);
    return ok && bytes == sizeof(magic) && magic == MS_PING_MAGIC && statusOk &&
           statusBytes == sizeof(status) && status.Version == MS_CONTROL_VERSION;
}

static bool ProbeNet()
{
    HANDLE device = CreateFileW(NS_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        std::printf("NetSpoof open failed gle=%lu\n", GetLastError());
        return false;
    }
    ULONG magic = 0;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(device, NS_IOCTL_PING, nullptr, 0, &magic,
                              sizeof(magic), &bytes, nullptr);
    NS_CONTROL_STATUS status = {};
    DWORD statusBytes = 0;
    BOOL statusOk = DeviceIoControl(device, NS_IOCTL_CONTROL_STATUS, nullptr, 0,
                                    &status, sizeof(status), &statusBytes, nullptr);
    CloseHandle(device);
    std::printf("NetSpoof ping=%s magic=%08lX status=%s version=%lu attached=%lu total=%lu\n",
                ok ? "PASS" : "FAIL", magic, statusOk ? "PASS" : "FAIL",
                status.Version, status.AttachedModules, status.AttachTotal);
    return ok && bytes == sizeof(magic) && magic == NS_PING_MAGIC && statusOk &&
           statusBytes == sizeof(status) && status.Version == NS_CONTROL_VERSION;
}

int main(int argc, char** argv)
{
    bool mac = ProbeMac();
    bool net = ProbeNet();
    bool hic = true;
    if (argc == 2 && std::strcmp(argv[1], "--hic") == 0) {
        hic = ProbeHic();
    }
    return mac && net && hic ? 0 : 1;
}
