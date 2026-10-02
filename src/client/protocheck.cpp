// protocheck.cpp — probe dos canais NVMe admin alternativos (diagnóstico)
// Uso: protocheck.exe [driveIndex]
#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <cstdint>
#include <cstring>

#pragma comment(lib, "kernel32.lib")

static void PrintSn(const char* tag, const uint8_t* identify) {
    char sn[21]; memcpy(sn, identify + 4, 20); sn[20] = 0;
    printf("  %-28s SN=\"%s\"\n", tag, sn);
}

int main(int argc, char** argv) {
    int idx = (argc > 1) ? atoi(argv[1]) : 0;
    wchar_t path[32];
    swprintf(path, 32, L"\\\\.\\PhysicalDrive%d", idx);
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("open gle=%lu\n", GetLastError()); return 1; }

    // --- A: QPROP ProtocolSpecific (como o fpcheck canal 6) ---
    {
        struct { STORAGE_PROPERTY_QUERY q; STORAGE_PROTOCOL_SPECIFIC_DATA spd; } in = {};
        in.q.PropertyId = StorageDeviceProtocolSpecificProperty;
        in.q.QueryType  = PropertyStandardQuery;
        in.spd.ProtocolType = ProtocolTypeNvme;
        in.spd.DataType     = NVMeDataTypeIdentify;
        in.spd.ProtocolDataRequestValue = 1;
        in.spd.ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
        in.spd.ProtocolDataLength = 4096;
        uint8_t out[sizeof(STORAGE_PROTOCOL_DATA_DESCRIPTOR) + 4096] = {};
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &in, sizeof(in),
                                  out, sizeof(out), &ret, nullptr);
        printf("A QPROP/ProtoSpec : %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) {
            auto* d = (STORAGE_PROTOCOL_DATA_DESCRIPTOR*)out;
            PrintSn("A", out + d->ProtocolSpecificData.ProtocolDataOffset);
        }
    }

    // --- B: QPROP ProtocolSpecific com Length=4096 mas SubValue=NSID 1 ---
    {
        struct { STORAGE_PROPERTY_QUERY q; STORAGE_PROTOCOL_SPECIFIC_DATA spd; } in = {};
        in.q.PropertyId = StorageDeviceProtocolSpecificProperty;
        in.q.QueryType  = PropertyStandardQuery;
        in.spd.ProtocolType = ProtocolTypeNvme;
        in.spd.DataType     = NVMeDataTypeIdentify;
        in.spd.ProtocolDataRequestValue = 1;   // CNS controller
        in.spd.ProtocolDataRequestSubValue = 1; // NSID=1 (alguns stacks exigem)
        in.spd.ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
        in.spd.ProtocolDataLength = 4096;
        uint8_t out[sizeof(STORAGE_PROTOCOL_DATA_DESCRIPTOR) + 4096] = {};
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &in, sizeof(in),
                                  out, sizeof(out), &ret, nullptr);
        printf("B QPROP/ProtoSpec NSID1: %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) {
            auto* d = (STORAGE_PROTOCOL_DATA_DESCRIPTOR*)out;
            PrintSn("B", out + d->ProtocolSpecificData.ProtocolDataOffset);
        }
    }

    // --- C: IOCTL_STORAGE_PROTOCOL_COMMAND (METHOD_NEITHER, NVMe admin direto) ---
    {
        struct {
            STORAGE_PROTOCOL_COMMAND cmd;
            uint8_t nvmeCmd[64];
            uint8_t data[4096];
        } buf = {};
        buf.cmd.Version = STORAGE_PROTOCOL_STRUCTURE_VERSION;
        buf.cmd.Length  = sizeof(STORAGE_PROTOCOL_COMMAND);
        buf.cmd.ProtocolType = ProtocolTypeNvme;
        buf.cmd.Flags = STORAGE_PROTOCOL_COMMAND_FLAG_ADAPTER_REQUEST;
        buf.cmd.CommandLength = 64;
        buf.cmd.DataFromDeviceTransferLength = 4096;
        buf.cmd.DataFromDeviceBufferOffset = offsetof(decltype(buf), data);
        buf.cmd.TimeOutValue = 10;
        // NVMe Identify Controller: CDW0=0x06, CDW10=1
        *(uint32_t*)(buf.nvmeCmd + 0)  = 0x06;
        *(uint32_t*)(buf.nvmeCmd + 40) = 1;   // CDW10
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_PROTOCOL_COMMAND,
                                  &buf, sizeof(buf), &buf, sizeof(buf), &ret, nullptr);
        printf("C PROTOCOL_COMMAND: %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) PrintSn("C", buf.data);
    }

    // --- D: igual C mas sem ADAPTER_REQUEST flag ---
    {
        struct {
            STORAGE_PROTOCOL_COMMAND cmd;
            uint8_t nvmeCmd[64];
            uint8_t data[4096];
        } buf = {};
        buf.cmd.Version = STORAGE_PROTOCOL_STRUCTURE_VERSION;
        buf.cmd.Length  = sizeof(STORAGE_PROTOCOL_COMMAND);
        buf.cmd.ProtocolType = ProtocolTypeNvme;
        buf.cmd.Flags = 0;
        buf.cmd.CommandLength = 64;
        buf.cmd.DataFromDeviceTransferLength = 4096;
        buf.cmd.DataFromDeviceBufferOffset = offsetof(decltype(buf), data);
        buf.cmd.TimeOutValue = 10;
        *(uint32_t*)(buf.nvmeCmd + 0)  = 0x06;
        *(uint32_t*)(buf.nvmeCmd + 40) = 1;
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_PROTOCOL_COMMAND,
                                  &buf, sizeof(buf), &buf, sizeof(buf), &ret, nullptr);
        printf("D PROTOCOL_COMMAND noflag: %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) PrintSn("D", buf.data);
    }

    CloseHandle(h);
    return 0;
}
