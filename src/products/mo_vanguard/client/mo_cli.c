// mo_cli.c — client user-mode para M+O (CLI)

#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "../inc/mo_vanguard.h"

static int g_ChannelIsNull = 0;

static HANDLE OpenMoDevice(VOID)
{
    HANDLE h = CreateFileA(
        "\\\\.\\MoVanguard",
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (h != INVALID_HANDLE_VALUE)
        return h;

    // Fallback: canal stealth (INTERCEPT_COMM). Driver mapeado via KDU/
    // kdmapper nao tem device proprio; o modulo hooka IRP_MJ_DEVICE_CONTROL
    // de \Device\Null. \\.\Null abre SEMPRE, mesmo sem o hook — validar com
    // PING e exigir o marcador de canal na resposta.
    h = CreateFileA(
        "\\\\.\\NUL",
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (h == INVALID_HANDLE_VALUE)
        return h;

    {
        MO_PING_REQUEST req = { MO_REQUEST_MAGIC, 1 };
        MO_PING_RESPONSE res = { 0 };
        DWORD returned = 0;
        if (DeviceIoControl(h, MO_IOCTL_PING, &req, sizeof(req),
                            &res, sizeof(res), &returned, NULL) &&
            returned == sizeof(res) &&
            (res.Flags & MO_PING_FLAG_CHANNEL_MARKER) != 0) {
            g_ChannelIsNull = 1;
            return h;
        }
    }
    CloseHandle(h);
    return INVALID_HANDLE_VALUE;
}

static int CmdPing(HANDLE h)
{
    MO_PING_REQUEST req = { MO_REQUEST_MAGIC, 1 };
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
    req.Magic = MO_REQUEST_MAGIC;
    req.Target = (uint32_t)strtoul(argv[2], NULL, 0);

    if (!DeviceIoControl(h, MO_IOCTL_KILLER_STATUS, &req, sizeof(req),
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "status: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("status: detected=%u driverLoaded=%u serviceRunning=%u\n"
           "  driverBase=0x%llX driverSize=0x%llX\n"
           "  entryPoint=0x%llX\n"
           "  .text=0x%llX (0x%X)\n"
           "  .data=0x%llX (0x%X)\n"
           "  notifyCallbacks=%u obCallbacks=%u hooks=%u\n",
           res.Detected, res.DriverLoaded, res.ServiceRunning,
           res.DriverBase, res.DriverSize,
           res.DriverEntryPoint,
           res.TextSectionVa, res.TextSectionSize,
           res.DataSectionVa, res.DataSectionSize,
           res.CallbackCount, res.ObCallbackCount, res.HookCount);
    return 0;
}

static int CmdAttach(HANDLE h, int argc, char** argv)
{
    MO_CHEAT_ATTACH_REQUEST req = { 0 };
    MO_CHEAT_ATTACH_RESPONSE res = { 0 };
    DWORD returned;

    if (argc < 3) {
        fprintf(stderr, "usage: attach <pid>\n");
        return 1;
    }
    req.Magic = MO_REQUEST_MAGIC;
    req.ProcessId = (uint32_t)strtoul(argv[2], NULL, 0);

    if (!DeviceIoControl(h, MO_IOCTL_CHEAT_ATTACH, &req, sizeof(req),
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "attach: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("attach: status=%u errorInfo=0x%08X cr3=0x%llX peb=0x%llX base=0x%llX size=0x%llX\n",
           res.Status, res.ErrorInfo, res.Cr3, res.Peb, res.BaseAddress, res.BaseSize);
    return 0;
}

static int CmdRead(HANDLE h, int argc, char** argv)
{
    MO_CHEAT_RW_REQUEST* req = NULL;
    MO_CHEAT_RW_RESPONSE* res = NULL;
    DWORD returned;
    uint32_t pid;
    uint64_t addr;
    uint32_t size;
    int ret = 1;

    if (argc < 5) {
        fprintf(stderr, "usage: read <pid> <address> <size>\n");
        return 1;
    }
    pid = (uint32_t)strtoul(argv[2], NULL, 0);
    addr = (uint64_t)strtoull(argv[3], NULL, 0);
    size = (uint32_t)strtoul(argv[4], NULL, 0);
    if (size == 0 || size > 4096) {
        fprintf(stderr, "read: size must be 1..4096\n");
        return 1;
    }

    req = (MO_CHEAT_RW_REQUEST*)calloc(1, FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data) + size);
    res = (MO_CHEAT_RW_RESPONSE*)calloc(1, FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data) + size);
    if (!req || !res) {
        fprintf(stderr, "read: out of memory\n");
        goto Cleanup;
    }

    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = pid;
    req->Address = addr;
    req->Size = size;

    if (!DeviceIoControl(h, MO_IOCTL_CHEAT_READ, req,
                         FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data) + size,
                         res, FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data) + size,
                         &returned, NULL)) {
        fprintf(stderr, "read: DeviceIoControl failed %lu\n", GetLastError());
        goto Cleanup;
    }

    printf("read: status=%u transferred=%u\n", res->Status, res->Transferred);
    if (res->Transferred > 0) {
        uint32_t i;
        for (i = 0; i < res->Transferred; i++) {
            printf("%02X ", res->Data[i]);
            if ((i + 1) % 16 == 0)
                printf("\n");
        }
        if (res->Transferred % 16)
            printf("\n");
    }
    ret = 0;

Cleanup:
    free(req);
    free(res);
    return ret;
}

static int CmdWrite(HANDLE h, int argc, char** argv)
{
    MO_CHEAT_RW_REQUEST* req = NULL;
    MO_CHEAT_RW_RESPONSE res = { 0 };
    DWORD returned;
    uint32_t pid;
    uint64_t addr;
    uint32_t size;
    int ret = 1;
    int i;

    if (argc < 5) {
        fprintf(stderr, "usage: write <pid> <address> <hex bytes...>\n");
        return 1;
    }
    pid = (uint32_t)strtoul(argv[2], NULL, 0);
    addr = (uint64_t)strtoull(argv[3], NULL, 0);
    size = (uint32_t)(argc - 4);

    req = (MO_CHEAT_RW_REQUEST*)calloc(1, FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data) + size);
    if (!req) {
        fprintf(stderr, "write: out of memory\n");
        return 1;
    }

    for (i = 0; i < (int)size; i++) {
        req->Data[i] = (uint8_t)strtoul(argv[4 + i], NULL, 16);
    }
    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = pid;
    req->Address = addr;
    req->Size = size;

    if (!DeviceIoControl(h, MO_IOCTL_CHEAT_WRITE, req,
                         FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data) + size,
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "write: DeviceIoControl failed %lu\n", GetLastError());
        goto Cleanup;
    }

    printf("write: status=%u transferred=%u\n", res.Status, res.Transferred);
    ret = 0;

Cleanup:
    free(req);
    return ret;
}

static int CmdScan(HANDLE h, int argc, char** argv)
{
    MO_CHEAT_SCAN_REQUEST* req = NULL;
    MO_CHEAT_SCAN_RESULT res = { 0 };
    DWORD returned;
    uint32_t pid;
    uint64_t start, end;
    uint32_t patLen;
    int ret = 1;
    int i;

    if (argc < 5) {
        fprintf(stderr, "usage: scan <pid> <start> <end> <hex bytes...>\n");
        return 1;
    }
    pid = (uint32_t)strtoul(argv[2], NULL, 0);
    start = (uint64_t)strtoull(argv[3], NULL, 0);
    end = (uint64_t)strtoull(argv[4], NULL, 0);
    patLen = (uint32_t)(argc - 5);
    if (patLen == 0 || patLen > 64) {
        fprintf(stderr, "scan: pattern length must be 1..64\n");
        return 1;
    }

    req = (MO_CHEAT_SCAN_REQUEST*)calloc(1, FIELD_OFFSET(MO_CHEAT_SCAN_REQUEST, Pattern) + patLen);
    if (!req) {
        fprintf(stderr, "scan: out of memory\n");
        return 1;
    }

    for (i = 0; i < (int)patLen; i++) {
        req->Pattern[i] = (uint8_t)strtoul(argv[5 + i], NULL, 16);
    }
    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = pid;
    req->StartVa = start;
    req->EndVa = end;
    req->PatternLength = patLen;

    if (!DeviceIoControl(h, MO_IOCTL_CHEAT_SCAN, req,
                         FIELD_OFFSET(MO_CHEAT_SCAN_REQUEST, Pattern) + patLen,
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "scan: DeviceIoControl failed %lu\n", GetLastError());
        goto Cleanup;
    }

    printf("scan: status=%u matches=%u\n", res.Status, res.MatchCount);
    for (i = 0; i < (int)min(16, res.MatchCount); i++) {
        printf("  [%-2d] 0x%llX\n", i, res.Matches[i]);
    }
    ret = 0;

Cleanup:
    free(req);
    return ret;
}

static int CmdNeutralize(HANDLE h, int argc, char** argv)
{
    MO_KILLER_NEUTRALIZE_REQUEST req = { 0 };
    MO_KILLER_NEUTRALIZE_RESPONSE res = { 0 };
    DWORD returned;

    if (argc < 4) {
        fprintf(stderr, "usage: neutralize <target> <flags> [baseHex sizeHex]  (0x1=callbacks 0x2=handles 0x4=comm 0x8=ARM 0x10=alvo-explicito; sem ARM = dry-run)\n");
        return 1;
    }
    req.Magic = MO_REQUEST_MAGIC;
    req.Target = (uint32_t)strtoul(argv[2], NULL, 0);
    req.Flags = (uint32_t)strtoul(argv[3], NULL, 0);
    if (argc >= 6) {
        req.TargetBase = (uint64_t)strtoull(argv[4], NULL, 16);
        req.TargetSize = (uint64_t)strtoull(argv[5], NULL, 16);
        req.Flags |= MO_KILLER_NEUTRALIZE_FLAG_EXPLICIT_TARGET;
    }

    if (!DeviceIoControl(h, MO_IOCTL_KILLER_NEUTRALIZE, &req, sizeof(req),
                         &res, sizeof(res), &returned, NULL)) {
        fprintf(stderr, "neutralize: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("neutralize: status=%u taken=0x%X failed=0x%X detected=%u\n",
           res.Status, res.ActionsTaken, res.ActionsFailed, res.DetectedCount);
    return 0;
}

int main(int argc, char** argv)
{
    HANDLE h;
    int ret = 1;

    if (argc < 2) {
        fprintf(stderr,
            "Usage: mo_cli <ping | status <target> | neutralize <target> <flags> | "
            "attach <pid> | read <pid> <addr> <size> | write <pid> <addr> <hex...> | "
            "scan <pid> <start> <end> <hex...>>\n");
        return 1;
    }

    h = OpenMoDevice();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Failed to open MoVanguard device (SCM) ou canal stealth \\\\.\\NUL: %lu\n", GetLastError());
        return 1;
    }

    if (_stricmp(argv[1], "ping") == 0) {
        ret = CmdPing(h);
    } else if (_stricmp(argv[1], "status") == 0) {
        ret = CmdStatus(h, argc, argv);
    } else if (_stricmp(argv[1], "attach") == 0) {
        ret = CmdAttach(h, argc, argv);
    } else if (_stricmp(argv[1], "read") == 0) {
        ret = CmdRead(h, argc, argv);
    } else if (_stricmp(argv[1], "write") == 0) {
        ret = CmdWrite(h, argc, argv);
    } else if (_stricmp(argv[1], "scan") == 0) {
        ret = CmdScan(h, argc, argv);
    } else if (_stricmp(argv[1], "neutralize") == 0) {
        ret = CmdNeutralize(h, argc, argv);
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
    }

    CloseHandle(h);
    return ret;
}
