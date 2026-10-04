#include <windows.h>
#include <winioctl.h>
#include <intrin.h>
#include <cstdio>
#include <cstring>

#include "../macspoof/ms_control.h"
#include "../netspoof/ns_control.h"

#define HIC_WIN32_NAME L"\\\\.\\HicComm"
#define HVCORE_WIN32_NAME L"\\\\.\\HvCorePhaseC"
#define IOCTL_HV_HIC_BRIDGE_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xBB0, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HIC_SEND_COMMAND \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HIC_GET_STATUS \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HIC_HANDSHAKE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HIC_GET_VERSION \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define HIC_MAGIC 0x4849435F48564D00ULL
#define HIC_VERSION 1U
#define HIC_RESPONSE_FLAG 0x00000001U
#define HIC_PAYLOAD_MAX 4096U
#define HIC_RESULT_SUCCESS 0U
#define HIC_RESULT_INVALID_COMMAND 3U

enum HIC_COMMAND : UINT32 {
    HicGetStatus = 20,
    HicGetDiagnostics = 21,
    HicGetStatistics = 22,
    HicSyncClock = 30,
    HicTscCalibrate = 31,
    HicSessionClose = 42,
    HicUnsupportedGpuOverride = 50
};

typedef struct _HIC_PACKET {
    UINT64 Magic;
    UINT32 Version;
    UINT32 CommandId;
    UINT32 PayloadSize;
    UINT32 Flags;
    UINT64 SequenceNumber;
    UINT64 Timestamp;
    UINT8 SessionToken[32];
    UINT8 Mac[32];
    UINT8 Payload[HIC_PAYLOAD_MAX];
} HIC_PACKET;

typedef struct _HIC_SEND_INPUT { HIC_PACKET Packet; } HIC_SEND_INPUT;
typedef struct _HIC_SEND_OUTPUT {
    HIC_PACKET ResponsePacket;
    LONG HypercallStatus;
} HIC_SEND_OUTPUT;

typedef struct _HIC_HANDSHAKE_INPUT {
    UINT64 ClientNonce;
    UINT32 ClientVersion;
    UINT8 PublicKey[32];
} HIC_HANDSHAKE_INPUT;

typedef struct _HIC_HANDSHAKE_OUTPUT {
    UINT8 Success;
    UINT64 ServerNonce;
    UINT8 SessionToken[32];
    UINT8 ServerPublicKey[32];
    UINT64 SessionExpiryMs;
    UINT32 SupportedCommands[64];
    UINT32 SupportedCommandCount;
} HIC_HANDSHAKE_OUTPUT;

typedef struct _HIC_STATUS_OUTPUT {
    UINT8 HypervisorPresent;
    UINT8 HypervisorActive;
    UINT32 HypervisorVersion;
    UINT32 DriverVersion;
    UINT64 TotalHypercalls;
    UINT64 SuccessfulHypercalls;
    UINT64 FailedHypercalls;
    UINT64 RejectedHypercalls;
    UINT8 SessionActive;
    UINT8 SessionToken[32];
    UINT64 SessionExpiryMs;
    CHAR LastError[256];
    UINT32 LastErrorCode;
} HIC_STATUS_OUTPUT;

typedef struct _HIC_BRIDGE_STATUS {
    UINT32 Version;
    UINT32 Size;
    UINT32 CoreVersion;
    UINT32 DriverLoaded;
    UINT32 Initialized;
    UINT32 SvmEnabled;
    UINT32 NptEnabled;
    UINT32 NptPoolReady;
    UINT32 VirtualizationSupported;
    UINT32 Backend;
    UINT32 ActiveProcessorCount;
    UINT32 TacticalState;
    UINT64 TscFrequencyHz;
    UINT64 VmEntryCount;
    UINT64 VmExitCount;
    UINT64 EjectCount;
    UINT64 ConfigGeneration;
    UINT64 TacticalTotalAnomalyCount;
    UINT64 Reserved[4];
} HIC_BRIDGE_STATUS;

typedef struct _HIC_CLOCK_PAYLOAD {
    UINT32 Version;
    UINT32 Size;
    UINT64 GuestTsc;
    UINT64 HostTsc;
    UINT64 TscFrequencyHz;
    INT64 TscOffset;
    UINT64 RoundTripCycles;
} HIC_CLOCK_PAYLOAD;

typedef struct _HIC_VERSION_OUTPUT {
    UINT32 DriverVersionMajor;
    UINT32 DriverVersionMinor;
    UINT32 DriverVersionBuild;
    UINT32 ProtocolVersion;
    UINT64 BuildTimestamp;
    CHAR BuildInfo[128];
} HIC_VERSION_OUTPUT;

static_assert(sizeof(HIC_PACKET) == 4200, "HIC packet ABI mismatch");
static_assert(sizeof(HIC_SEND_OUTPUT) == 4208, "HIC send ABI mismatch");
static_assert(sizeof(HIC_HANDSHAKE_INPUT) == 48, "HIC handshake input ABI mismatch");
static_assert(sizeof(HIC_HANDSHAKE_OUTPUT) == 352, "HIC handshake output ABI mismatch");
static_assert(sizeof(HIC_STATUS_OUTPUT) == 360, "HIC status ABI mismatch");
static_assert(sizeof(HIC_BRIDGE_STATUS) == 128, "HIC bridge ABI mismatch");
static_assert(sizeof(HIC_CLOCK_PAYLOAD) == 48, "HIC clock ABI mismatch");

static bool ProbeCoreHicBridge()
{
    HANDLE device = CreateFileW(HVCORE_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        std::printf("HvCore bridge open failed gle=%lu\n", GetLastError());
        return false;
    }
    HIC_BRIDGE_STATUS bridge = {};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(device, IOCTL_HV_HIC_BRIDGE_STATUS,
                              nullptr, 0, &bridge, sizeof(bridge),
                              &bytes, nullptr);
    CloseHandle(device);
    bool passed = ok && bytes == sizeof(bridge) && bridge.Version == 1 &&
                  bridge.Size == sizeof(bridge) && bridge.CoreVersion == 3 &&
                  bridge.DriverLoaded != 0 && bridge.Initialized != 0 &&
                  bridge.SvmEnabled != 0 && bridge.NptEnabled != 0 &&
                  bridge.NptPoolReady != 0 &&
                  bridge.VirtualizationSupported != 0 &&
                  bridge.TscFrequencyHz != 0;
    std::printf("HvCore HIC bridge=%s core=%lu svm=%lu npt=%lu tsc=%llu\n",
                passed ? "PASS" : "FAIL", bridge.CoreVersion,
                bridge.SvmEnabled, bridge.NptEnabled,
                static_cast<unsigned long long>(bridge.TscFrequencyHz));
    return passed;
}

static void HicMac(UINT8 out[32], const UINT8 key[32], const HIC_PACKET& packet)
{
    const UINT8* data = reinterpret_cast<const UINT8*>(&packet);
    const UINT32 dataLength = static_cast<UINT32>(FIELD_OFFSET(HIC_PACKET, Mac));
    for (UINT32 i = 0; i < 32; ++i) {
        out[i] = key[i] ^ data[i % dataLength] ^
                 static_cast<UINT8>(dataLength >> (i % 8));
    }
}

static bool HicSend(HANDLE device, UINT32 command, UINT64 sequence,
                    const UINT8 token[32], const UINT8 secret[32],
                    const void* payload, UINT32 payloadSize,
                    UINT32 expectedResult)
{
    HIC_SEND_INPUT input = {};
    HIC_SEND_OUTPUT output = {};
    DWORD bytes = 0;

    input.Packet.Magic = HIC_MAGIC;
    input.Packet.Version = HIC_VERSION;
    input.Packet.CommandId = command;
    input.Packet.PayloadSize = payloadSize;
    input.Packet.SequenceNumber = sequence;
    input.Packet.Timestamp = __rdtsc();
    std::memcpy(input.Packet.SessionToken, token, 32);
    if (payload != nullptr && payloadSize != 0)
        std::memcpy(input.Packet.Payload, payload, payloadSize);
    HicMac(input.Packet.Mac, secret, input.Packet);

    BOOL ok = DeviceIoControl(device, IOCTL_HIC_SEND_COMMAND,
                              &input, sizeof(input), &output, sizeof(output),
                              &bytes, nullptr);
    bool valid = ok && bytes == sizeof(output) &&
                 output.HypercallStatus == 0 &&
                 output.ResponsePacket.Magic == HIC_MAGIC &&
                 output.ResponsePacket.Version == HIC_VERSION &&
                 (output.ResponsePacket.Flags & HIC_RESPONSE_FLAG) != 0 &&
                 output.ResponsePacket.CommandId == expectedResult;
    UINT8 responseMac[32] = {};
    HicMac(responseMac, secret, output.ResponsePacket);
    valid = valid && std::memcmp(responseMac, output.ResponsePacket.Mac, 32) == 0;

    if (expectedResult == HIC_RESULT_SUCCESS &&
        (command == HicGetStatus || command == HicGetDiagnostics ||
         command == HicGetStatistics)) {
        const auto* bridge = reinterpret_cast<const HIC_BRIDGE_STATUS*>(
            output.ResponsePacket.Payload);
        valid = valid && output.ResponsePacket.PayloadSize == sizeof(*bridge) &&
                bridge->Version == 1 && bridge->Size == sizeof(*bridge) &&
                bridge->CoreVersion == 3 && bridge->DriverLoaded != 0 &&
                bridge->Initialized != 0 && bridge->SvmEnabled != 0 &&
                bridge->NptEnabled != 0 && bridge->NptPoolReady != 0 &&
                bridge->VirtualizationSupported != 0 &&
                bridge->TscFrequencyHz != 0;
    }
    if (expectedResult == HIC_RESULT_SUCCESS &&
        (command == HicSyncClock || command == HicTscCalibrate)) {
        const auto* clock = reinterpret_cast<const HIC_CLOCK_PAYLOAD*>(
            output.ResponsePacket.Payload);
        valid = valid && output.ResponsePacket.PayloadSize == sizeof(*clock) &&
                clock->Version == 1 && clock->Size == sizeof(*clock) &&
                clock->HostTsc != 0 && clock->TscFrequencyHz != 0;
    }
    std::printf("HicComm command=%lu result=%lu %s\n",
                static_cast<unsigned long>(command),
                static_cast<unsigned long>(output.ResponsePacket.CommandId),
                valid ? "PASS" : "FAIL");
    return valid;
}

static bool ProbeHic()
{
    HANDLE device = CreateFileW(HIC_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        std::printf("HicComm open failed gle=%lu\n", GetLastError());
        return false;
    }
    bool passed = true;
    HIC_VERSION_OUTPUT version = {};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(device, IOCTL_HIC_GET_VERSION, nullptr, 0,
                              &version, sizeof(version), &bytes, nullptr);
    std::printf("HicComm version=%s %lu.%lu.%lu protocol=%lu bytes=%lu info=%s\n",
                ok ? "PASS" : "FAIL", version.DriverVersionMajor,
                version.DriverVersionMinor, version.DriverVersionBuild,
                version.ProtocolVersion, bytes, version.BuildInfo);
    passed = passed && ok && bytes == sizeof(version) &&
             version.DriverVersionMajor == 1 && version.DriverVersionMinor == 1 &&
             version.DriverVersionBuild == 2 &&
             version.ProtocolVersion == HIC_VERSION;

    HIC_STATUS_OUTPUT status = {};
    bytes = 0;
    ok = DeviceIoControl(device, IOCTL_HIC_GET_STATUS, nullptr, 0,
                         &status, sizeof(status), &bytes, nullptr);
    passed = passed && ok && bytes == sizeof(status) &&
             status.HypervisorPresent != 0 && status.HypervisorActive != 0 &&
             status.HypervisorVersion == 3 && status.SessionActive == 0;
    std::printf("HicComm core-status=%s phasec=%lu session=%u\n",
                passed ? "PASS" : "FAIL", status.HypervisorVersion,
                status.SessionActive);

    UINT8 clientPrivate[32] = {};
    HIC_HANDSHAKE_INPUT handshake = {};
    HIC_HANDSHAKE_OUTPUT negotiated = {};
    for (UINT32 i = 0; i < 32; ++i) {
        clientPrivate[i] = static_cast<UINT8>(0x31U + i);
        handshake.PublicKey[i] = clientPrivate[i] ^
            static_cast<UINT8>(0xA5U + static_cast<UINT8>(i * 7));
    }
    handshake.ClientNonce = __rdtsc();
    handshake.ClientVersion = HIC_VERSION;
    bytes = 0;
    ok = DeviceIoControl(device, IOCTL_HIC_HANDSHAKE,
                         &handshake, sizeof(handshake),
                         &negotiated, sizeof(negotiated), &bytes, nullptr);
    const UINT32 expectedCommands[6] = {
        HicGetStatus, HicGetDiagnostics, HicGetStatistics,
        HicSyncClock, HicTscCalibrate, HicSessionClose
    };
    bool commandSet = negotiated.SupportedCommandCount == 6;
    for (UINT32 i = 0; i < 6 && commandSet; ++i)
        commandSet = negotiated.SupportedCommands[i] == expectedCommands[i];
    passed = passed && ok && bytes == sizeof(negotiated) &&
             negotiated.Success != 0 && negotiated.SessionExpiryMs == 300000 &&
             commandSet;
    std::printf("HicComm handshake=%s supported=%lu\n",
                (ok && commandSet) ? "PASS" : "FAIL",
                negotiated.SupportedCommandCount);

    UINT8 secret[32] = {};
    for (UINT32 i = 0; i < 32; ++i)
        secret[i] = clientPrivate[i] ^ negotiated.ServerPublicKey[i];

    UINT64 sequence = 1;
    passed = HicSend(device, HicGetStatus, sequence++, negotiated.SessionToken,
                     secret, nullptr, 0, HIC_RESULT_SUCCESS) && passed;
    passed = HicSend(device, HicGetDiagnostics, sequence++, negotiated.SessionToken,
                     secret, nullptr, 0, HIC_RESULT_SUCCESS) && passed;
    passed = HicSend(device, HicGetStatistics, sequence++, negotiated.SessionToken,
                     secret, nullptr, 0, HIC_RESULT_SUCCESS) && passed;
    HIC_CLOCK_PAYLOAD clockRequest = {};
    clockRequest.Version = 1;
    clockRequest.Size = sizeof(clockRequest);
    clockRequest.GuestTsc = __rdtsc();
    passed = HicSend(device, HicSyncClock, sequence++, negotiated.SessionToken,
                     secret, &clockRequest, sizeof(clockRequest),
                     HIC_RESULT_SUCCESS) && passed;
    passed = HicSend(device, HicTscCalibrate, sequence++, negotiated.SessionToken,
                     secret, nullptr, 0, HIC_RESULT_SUCCESS) && passed;
    passed = HicSend(device, HicUnsupportedGpuOverride, sequence++,
                     negotiated.SessionToken, secret, nullptr, 0,
                     HIC_RESULT_INVALID_COMMAND) && passed;
    passed = HicSend(device, HicSessionClose, sequence++, negotiated.SessionToken,
                     secret, nullptr, 0, HIC_RESULT_SUCCESS) && passed;

    RtlZeroMemory(&status, sizeof(status));
    bytes = 0;
    ok = DeviceIoControl(device, IOCTL_HIC_GET_STATUS, nullptr, 0,
                         &status, sizeof(status), &bytes, nullptr);
    passed = passed && ok && bytes == sizeof(status) && status.SessionActive == 0;
    std::printf("HicComm session-close=%s total=%llu success=%llu rejected=%llu\n",
                status.SessionActive == 0 ? "PASS" : "FAIL",
                static_cast<unsigned long long>(status.TotalHypercalls),
                static_cast<unsigned long long>(status.SuccessfulHypercalls),
                static_cast<unsigned long long>(status.RejectedHypercalls));
    CloseHandle(device);
    return passed;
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
    if (argc == 2 && std::strcmp(argv[1], "--core-hic") == 0)
        return ProbeCoreHicBridge() ? 0 : 1;
    if (argc == 2 && std::strcmp(argv[1], "--hic") == 0)
        return ProbeHic() ? 0 : 1;

    bool mac = ProbeMac();
    bool net = ProbeNet();
    return mac && net ? 0 : 1;
}
