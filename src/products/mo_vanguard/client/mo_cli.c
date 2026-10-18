// mo_cli.c — client user-mode para M+O (CLI)

#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include "../inc/mo_vanguard.h"

static HANDLE OpenMoDevice(VOID)
{
    return CreateFileA(
        "\\\\.\\MoVanguard",
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
}

static int CmdPing(HANDLE h)
{
    MO_PING_REQUEST req = { '1POM', 1 };
    MO_PING_RESPONSE res = { 0 };
    DWORD returned;

    if (!DeviceIoControl(h, MO_IOCTL_PING, &req, sizeof(req),
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "ping: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("ping: status=%u flags=%u driverBase=0x%llX hvActive=%llu\n",
           res.Status, res.Flags, res.DriverBase, res.HypervisorActive);
    return 0;
}

static int CmdStatus(HANDLE h, int argc, char** argv)
{
    MO_KILLER_STATUS_REQUEST req = { 0 };
    MO_KILLER_STATUS_RESPONSE res = { 0 };
    DWORD returned;

    if (argc < 3) {
        fprintf(stderr, "usage: status <target>\n");
        return 1;
    }
    req.Target = (uint32_t)strtoul(argv[2], NULL, 0);

    if (!DeviceIoControl(h, MO_IOCTL_KILLER_STATUS, &req, sizeof(req),
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "status: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("status: detected=%u driverLoaded=%u serviceRunning=%u "
           "driverBase=0x%llX callbacks=%u hooks=%u\n",
           res.Detected, res.DriverLoaded, res.ServiceRunning,
           res.DriverBase, res.CallbackCount, res.HookCount);
    return 0;
}

int main(int argc, char** argv)
{
    HANDLE h;
    int ret = 1;

    if (argc < 2) {
        fprintf(stderr, "Usage: mo_cli <ping | status <target>>\n");
        return 1;
    }

    h = OpenMoDevice();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Failed to open MoVanguard device: %lu\n", GetLastError());
        return 1;
    }

    if (_stricmp(argv[1], "ping") == 0) {
        ret = CmdPing(h);
    } else if (_stricmp(argv[1], "status") == 0) {
        ret = CmdStatus(h, argc, argv);
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
    }

    CloseHandle(h);
    return ret;
}
