// protocheck.cpp — probe dos canais NVMe admin alternativos (diagnóstico)
// Uso: protocheck.exe [driveIndex]
#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#pragma comment(lib, "kernel32.lib")

static void PrintSn(const char* tag, const uint8_t* identify) {
    char sn[21]; memcpy(sn, identify + 4, 20); sn[20] = 0;
    printf("  %-28s SN=\"%s\"\n", tag, sn);
}

int main(int argc, char** argv) {
    unsigned successfulChannels = 0;
    int idx = (argc > 1) ? atoi(argv[1]) : 0;
    wchar_t path[32];
    swprintf(path, 32, L"\\\\.\\PhysicalDrive%d", idx);
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("open gle=%lu\n", GetLastError()); return 1; }

    // --- A: Identify Controller via the adapter protocol property ---
    {
        const DWORD length = FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) +
                             sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + 4096;
        std::vector<uint8_t> buffer(length, 0);
        auto* query = reinterpret_cast<STORAGE_PROPERTY_QUERY*>(buffer.data());
        auto* spd = reinterpret_cast<STORAGE_PROTOCOL_SPECIFIC_DATA*>(query->AdditionalParameters);
        query->PropertyId = StorageAdapterProtocolSpecificProperty;
        query->QueryType  = PropertyStandardQuery;
        spd->ProtocolType = ProtocolTypeNvme;
        spd->DataType     = NVMeDataTypeIdentify;
        spd->ProtocolDataRequestValue = 1;
        spd->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
        spd->ProtocolDataLength = 4096;
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                                  buffer.data(), length, buffer.data(), length,
                                  &ret, nullptr);
        printf("A QPROP/ProtoSpec : %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) {
            successfulChannels++;
            auto* d = reinterpret_cast<STORAGE_PROTOCOL_DATA_DESCRIPTOR*>(buffer.data());
            auto* data = reinterpret_cast<uint8_t*>(&d->ProtocolSpecificData) +
                         d->ProtocolSpecificData.ProtocolDataOffset;
            PrintSn("A", data);
        }
    }

    // --- B: Identify Namespace 1 via the device protocol property ---
    {
        const DWORD length = FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) +
                             sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + 4096;
        std::vector<uint8_t> buffer(length, 0);
        auto* query = reinterpret_cast<STORAGE_PROPERTY_QUERY*>(buffer.data());
        auto* spd = reinterpret_cast<STORAGE_PROTOCOL_SPECIFIC_DATA*>(query->AdditionalParameters);
        query->PropertyId = StorageDeviceProtocolSpecificProperty;
        query->QueryType  = PropertyStandardQuery;
        spd->ProtocolType = ProtocolTypeNvme;
        spd->DataType     = NVMeDataTypeIdentify;
        spd->ProtocolDataRequestValue = 0;    // CNS specific namespace
        spd->ProtocolDataRequestSubValue = 1; // NSID 1
        spd->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
        spd->ProtocolDataLength = 4096;
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY,
                                  buffer.data(), length, buffer.data(), length,
                                  &ret, nullptr);
        printf("B QPROP/ProtoSpec NSID1: %s gle=%lu ret=%lu\n", ok ? "OK " : "FAIL", GetLastError(), ret);
        if (ok) {
            successfulChannels++;
            printf("  B Identify Namespace payload returned\n");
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
        if (ok) { successfulChannels++; PrintSn("C", buf.data); }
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
        if (ok) { successfulChannels++; PrintSn("D", buf.data); }
    }

    CloseHandle(h);
    printf("Protocol channels available: %u/4\n", successfulChannels);
    return successfulChannels != 0 ? 0 : 2;
}
