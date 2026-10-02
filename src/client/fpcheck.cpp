
// Build: ver build-client.bat. Uso: fpcheck.exe [driveIndex] [--report arq]
#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>
#include <ntdddisk.h>
#include <wbemidl.h>

// ATA_FLAGS_DRDQ_REQUIRED (nem sempre exposto no header deste kit)
#ifndef ATA_FLAGS_DRDQ_REQUIRED
#define ATA_FLAGS_DRDQ_REQUIRED 0x02
#endif
#include <comdef.h>
#include <intrin.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <atomic>
#include <fstream>

#pragma comment(lib, "wbemuuid.lib")

// ---- contrato espelhado do driver ----
#define HW_PROFILE_MAGIC    'FPSH'
#define HW_PROFILE_VERSION  1
#define MAX_PCI_OVERRIDES   16
#define MAX_MSR_OVERRIDES   16
#define IOCTL_SPOOF_LOAD_PROFILE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_ENABLE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_DISABLE      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SPOOF_STATUS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_READ_DATA)

#pragma pack(push, 1)
struct PCI_ID_OVERRIDE { uint8_t Bus, Device, Function, _rsv; uint16_t VendorId, DeviceId; };
struct MSR_OVERRIDE    { uint32_t Index; uint64_t AndMask, OrValue; };
struct HW_PROFILE {
    uint32_t Magic, Version, Size, Checksum;
    uint32_t Flags;
    uint8_t  SystemUuid[16];
    char     BaseboardSerial[64];
    char     ChassisSerial[64];
    char     BiosVersion[64];
    int64_t  TscOffset;
    uint8_t  MacAddress[6];
    char     DiskSerial[32];
    uint32_t PciOverrideCount;
    PCI_ID_OVERRIDE PciOverrides[MAX_PCI_OVERRIDES];
    uint32_t MsrOverrideCount;
    MSR_OVERRIDE MsrOverrides[MAX_MSR_OVERRIDES];
};
struct SPOOF_STATUS {
    uint32_t VirtualizedCpus;
    uint8_t  SpoofEnabled;
    uint64_t ExitCounts[64];
    uint64_t EptSwaps;
    uint64_t TscReads;
    uint64_t PatchCount[4];
    uint64_t NvmeArmFailures;
    uint64_t AddDeviceCalls;
    uint64_t AddDeviceOk;
    uint64_t AddDeviceFail;
    uint32_t LastAddDeviceStatus;
};
#pragma pack(pop)

#define NVME_FROM_DEV_TO_HOST 2
#define NVME_ADMIN_IDENTIFY   0x06
#define NVME_CNS_CONTROLLER   0x01
#define IOCTL_NVME_PASS_THROUGH CTL_CODE(0x4E, 0x800, METHOD_NEITHER, \
                                         FILE_READ_ACCESS | FILE_WRITE_DATA)
#pragma pack(push, 1)
struct NVME_COMMAND_MIN {
    uint32_t CDW0, NSID, CDW2, CDW3;
    uint64_t MPTR, PRP1, PRP2;
    uint32_t CDW10, CDW11, CDW12, CDW13, CDW14, CDW15;
};
struct NVME_PT_MIN {
    uint32_t Direction, QueueId, DataBufferLen, MetaDataLen, ReturnBufferLen;
    NVME_COMMAND_MIN Command;
    uint32_t Reserved[4];
};
#pragma pack(pop)

struct HandleGuard {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~HandleGuard() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
    operator HANDLE() const { return h; }
};

// ---- contrato HvCore (espelhado de hvcore/inc/hvcore.h) ----
#define HV_MAX_CPUS 64
#define IOCTL_HV_START   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STOP    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA01, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STATUS  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_BUFFERED, FILE_READ_DATA)
struct HV_STATUS {
    uint32_t State, CpuCount, GuestCount, VmxOnCount;
    uint64_t ExitCounts[64];
    int64_t  TscOffset[HV_MAX_CPUS];
};

static uint32_t Crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320 & -(int)(crc & 1));
    }
    return ~crc;
}

static std::string TrimSerial(const char* s, size_t len) {
    size_t end = len;
    while (end > 0 && (s[end-1] == ' ' || s[end-1] == '\0')) end--;
    size_t start = 0;
    while (start < end && (s[start] == ' ' || s[start] == '\0')) start++;
    return std::string(s + start, end - start);
}

static std::string HexDump(const uint8_t* p, size_t n) {
    std::string out; char tmp[4];
    for (size_t i = 0; i < n; i++) { snprintf(tmp, 4, "%02X ", p[i]); out += tmp; }
    return out;
}

struct ChannelResult {
    bool        available = false;
    std::string error;
    std::string trimmed;
    std::array<uint8_t, 20> raw{};
    size_t      rawLen = 0;
};

// ---- Canal 1: WMI ----
static ChannelResult ReadSerialWmi(int driveIndex) {
    ChannelResult r;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool coInit = SUCCEEDED(hr);
    if (!coInit && hr != RPC_E_CHANGED_MODE) { r.error = "CoInit"; return r; }

    IWbemLocator* loc = nullptr; IWbemServices* svc = nullptr;
    IEnumWbemClassObject* en = nullptr;
    hr = CoInitializeSecurity(nullptr, -1, nullptr, nullptr,
            RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
            nullptr, EOAC_NONE, nullptr);
    if (FAILED(hr) && hr != RPC_E_TOO_LATE) { r.error = "CoInitSec"; goto done; }
    hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IWbemLocator, (void**)&loc);
    if (FAILED(hr)) { r.error = "WbemLocator"; goto done; }
    hr = loc->ConnectServer(_bstr_t(L"ROOT\\CIMV2"), nullptr, nullptr, nullptr,
                            0, nullptr, nullptr, &svc);
    if (FAILED(hr)) { r.error = "ConnectServer"; goto done; }
    hr = CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                           RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                           nullptr, EOAC_NONE);
    if (FAILED(hr)) { r.error = "Blanket"; goto done; }
    {
        wchar_t q[128];
        swprintf(q, 128, L"SELECT SerialNumber FROM Win32_DiskDrive WHERE Index=%d", driveIndex);
        hr = svc->ExecQuery(_bstr_t(L"WQL"), _bstr_t(q),
                            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                            nullptr, &en);
        if (FAILED(hr)) { r.error = "ExecQuery"; goto done; }
        IWbemClassObject* obj = nullptr; ULONG ret = 0;
        if (en->Next(WBEM_INFINITE, 1, &obj, &ret) == S_OK && ret == 1) {
            VARIANT v; VariantInit(&v);
            if (SUCCEEDED(obj->Get(L"SerialNumber", 0, &v, nullptr, nullptr))
                && v.vt == VT_BSTR && v.bstrVal) {
                char buf[128] = {};
                WideCharToMultiByte(CP_ACP, 0, v.bstrVal, -1, buf, sizeof(buf)-1, 0, 0);
                r.trimmed = TrimSerial(buf, strlen(buf));
                r.rawLen = r.trimmed.size() < 20 ? r.trimmed.size() : 20;
                memcpy(r.raw.data(), r.trimmed.data(), r.rawLen);
                r.available = true;
            } else r.error = "SerialNumber vazio";
            VariantClear(&v); obj->Release();
        } else r.error = "disco nao achado WMI";
    }
done:
    if (en) en->Release(); if (svc) svc->Release(); if (loc) loc->Release();
    if (coInit) CoUninitialize();
    return r;
}

// ---- Canal 5: IOCTL_STORAGE_QUERY_PROPERTY direto (o que anti-cheat usa) ----
static ChannelResult ReadSerialQueryProp(HANDLE drive) {
    ChannelResult r;
    STORAGE_PROPERTY_QUERY q = {};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType  = PropertyStandardQuery;
    uint8_t buf[1024] = {};
    DWORD ret = 0;
    if (!DeviceIoControl(drive, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                         buf, sizeof(buf), &ret, nullptr)) {
        r.error = "QueryProp gle=" + std::to_string(GetLastError()); return r;
    }
    auto* d = (STORAGE_DEVICE_DESCRIPTOR*)buf;
    if (!d->SerialNumberOffset || d->SerialNumberOffset >= sizeof(buf)) {
        r.error = "sem serial no descriptor"; return r;
    }
    const char* s = (const char*)(buf + d->SerialNumberOffset);
    r.trimmed = TrimSerial(s, strnlen(s, sizeof(buf) - d->SerialNumberOffset));
    r.rawLen = r.trimmed.size() < 20 ? r.trimmed.size() : 20;
    memcpy(r.raw.data(), r.trimmed.data(), r.rawLen);
    r.available = true;
    return r;
}

// ---- Canal 2: ATA ----
static void AtaUnswapSerial(const uint8_t* identify, uint8_t* out20) {
    for (int i = 0; i < 10; i++) {
        out20[2*i]   = identify[20 + 2*i + 1];
        out20[2*i+1] = identify[20 + 2*i];
    }
}

static ChannelResult ReadSerialAta(HANDLE drive) {
    ChannelResult r;
    struct { ATA_PASS_THROUGH_EX apt; uint8_t data[512]; } buf = {};
    buf.apt.Length             = sizeof(ATA_PASS_THROUGH_EX);
    buf.apt.AtaFlags           = ATA_FLAGS_DATA_IN | ATA_FLAGS_DRDQ_REQUIRED;
    buf.apt.DataTransferLength = 512;
    buf.apt.TimeOutValue       = 3;
    buf.apt.DataBufferOffset   = offsetof(decltype(buf), data);
    buf.apt.CurrentTaskFile[6] = 0xEC;
    DWORD ret = 0;
    if (!DeviceIoControl(drive, IOCTL_ATA_PASS_THROUGH, &buf, sizeof(buf),
                         &buf, sizeof(buf), &ret, nullptr)) {
        r.error = "ATA_PT gle=" + std::to_string(GetLastError()); return r;
    }
    AtaUnswapSerial(buf.data, r.raw.data());
    r.rawLen = 20; r.trimmed = TrimSerial((char*)r.raw.data(), 20);
    r.available = true; return r;
}

// ---- Canal 3: NVMe ----
static ChannelResult ReadSerialNvme(HANDLE drive) {
    ChannelResult r;
    NVME_PT_MIN npt = {};
    npt.Direction       = NVME_FROM_DEV_TO_HOST;
    npt.QueueId         = 0;
    npt.DataBufferLen   = 4096;
    npt.MetaDataLen     = 0;
    npt.ReturnBufferLen = 4096;
    npt.Command.CDW0    = NVME_ADMIN_IDENTIFY;
    npt.Command.NSID    = 0;
    npt.Command.CDW10   = NVME_CNS_CONTROLLER;
    std::vector<uint8_t> data(4096, 0);
    DWORD ret = 0;
    if (!DeviceIoControl(drive, IOCTL_NVME_PASS_THROUGH, &npt, sizeof(npt),
                         data.data(), (DWORD)data.size(), &ret, nullptr)) {
        r.error = "NVMe_PT gle=" + std::to_string(GetLastError()); return r;
    }
    memcpy(r.raw.data(), data.data() + 4, 20);
    r.rawLen = 20; r.trimmed = TrimSerial((char*)r.raw.data(), 20);
    r.available = true; return r;
}

// ---- Canal 4: SMART ----
static ChannelResult ReadSerialSmart(HANDLE drive) {
    ChannelResult r;
    SENDCMDINPARAMS in = {};
    in.cBufferSize             = 512;
    in.irDriveRegs.bCommandReg = ID_CMD;
    in.bDriveNumber            = 0;
    std::vector<uint8_t> outBuf(sizeof(SENDCMDOUTPARAMS) + 512, 0);
    DWORD ret = 0;
    if (!DeviceIoControl(drive, SMART_RCV_DRIVE_DATA, &in, sizeof(in),
                         outBuf.data(), (DWORD)outBuf.size(), &ret, nullptr)) {
        r.error = "SMART gle=" + std::to_string(GetLastError()); return r;
    }
    auto* out = (SENDCMDOUTPARAMS*)outBuf.data();
    if (out->cBufferSize < 512) { r.error = "SMART payload curto"; return r; }
    AtaUnswapSerial(out->bBuffer, r.raw.data());
    r.rawLen = 20; r.trimmed = TrimSerial((char*)r.raw.data(), 20);
    r.available = true; return r;
}

// ---- Canal 6: QPROP ProtocolSpecific (NVMe Identify via query BUFFERED) ----
// Caminho moderno (smartctl/CrystalDiskInfo/AC em NVMe): NAO passa pelo
// NVME_PASS_THROUGH — e o Identify via buffered query. Se o filtro nao

static ChannelResult ReadSerialProtoSpec(HANDLE drive) {
    ChannelResult r;
    struct {
        STORAGE_PROPERTY_QUERY Query;
        STORAGE_PROTOCOL_SPECIFIC_DATA ProtoData;
    } q = {};
    q.Query.PropertyId = StorageDeviceProtocolSpecificProperty;
    q.Query.QueryType  = PropertyStandardQuery;
    q.ProtoData.ProtocolType = ProtocolTypeNvme;
    q.ProtoData.DataType     = NVMeDataTypeIdentify;
    q.ProtoData.ProtocolDataRequestValue    = 1;   // CNS = controller
    q.ProtoData.ProtocolDataRequestSubValue = 0;
    q.ProtoData.ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
    q.ProtoData.ProtocolDataLength = 4096;
    uint8_t buf[sizeof(STORAGE_PROTOCOL_DATA_DESCRIPTOR) + 4096] = {};
    DWORD ret = 0;
    if (!DeviceIoControl(drive, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                         buf, sizeof(buf), &ret, nullptr)) {
        r.error = "PROTO gle=" + std::to_string(GetLastError()); return r;
    }
    auto* d = (STORAGE_PROTOCOL_DATA_DESCRIPTOR*)buf;
    if (d->ProtocolSpecificData.ProtocolDataLength < 4096 ||
        d->ProtocolSpecificData.ProtocolDataOffset + 24 > sizeof(buf)) {
        r.error = "PROTO payload curto"; return r;
    }
    const uint8_t* data = buf + d->ProtocolSpecificData.ProtocolDataOffset;
    memcpy(r.raw.data(), data + 4, 20);            // SN = bytes 4..23 do Identify
    r.rawLen = 20; r.trimmed = TrimSerial((char*)r.raw.data(), 20);
    r.available = true; return r;
}

// ============================================================================
// PILAR 2 — Timing (Stage B: HvCore). Máquina QUIETA: powercfg SCHEME_MIN,
// afinidade e SMT idle ficam a cargo do operador (ver kernel-qa.md).
// ============================================================================
struct TimingStats {
    uint64_t min = ~0ULL, p50 = 0, p99 = 0;
    double   avg = 0;
};

static TimingStats MeasureCost(int op, int samples, int inner) {
    // op 0 = rdtsc, 1 = cpuid. Custo aparente por operação via par de rdtsc.
    std::vector<uint64_t> costs;
    costs.reserve(samples);
    for (int s = 0; s < samples; s++) {
        uint64_t t0 = __rdtsc();
        for (int i = 0; i < inner; i++) {
            if (op == 0) { (void)__rdtsc(); }
            else { int b[4]; __cpuid(b, 0); }
        }
        uint64_t t1 = __rdtsc();
        costs.push_back((t1 - t0) / (uint64_t)inner);
    }
    std::sort(costs.begin(), costs.end());
    TimingStats st;
    st.min = costs.front();
    st.p50 = costs[costs.size() / 2];
    st.p99 = costs[(costs.size() * 99) / 100];
    long double acc = 0;
    for (auto c : costs) acc += c;
    st.avg = (double)(acc / costs.size());
    return st;
}

static void PrintStats(const char* tag, const TimingStats& s) {
    printf("  %-18s min=%llu p50=%llu p99=%llu avg=%.1f\n",
           tag, s.min, s.p50, s.p99, s.avg);
}

// Drift cross-core: dois workers fixados, barreira inicial explícita e
// distribuição completa. O máximo é diagnóstico de preempção; o gate usa p99.
struct DriftStats {
    uint64_t p50, p95, p99, max;
    uint32_t above1k, above10k;
    bool valid;
};
struct DriftShared {
    std::atomic<long> epoch{0};
    std::atomic<long> arrive{0};
    std::atomic<long> ready{0};
    std::atomic<bool> go{false};
    std::atomic<bool> affinityOk{true};
    std::vector<uint64_t> t[2];
};
struct DriftWorkerCtx { DriftShared* sh; int slot; int core; };

static DWORD WINAPI DriftWorker(LPVOID p) {
    DriftWorkerCtx* w = (DriftWorkerCtx*)p;
    if (!SetThreadAffinityMask(GetCurrentThread(), KAFFINITY(1) << w->core)) {
        w->sh->affinityOk.store(false, std::memory_order_release);
        return 0;
    }
    w->sh->ready.fetch_add(1, std::memory_order_acq_rel);
    while (!w->sh->go.load(std::memory_order_acquire)) _mm_pause();
    int iters = (int)w->sh->t[0].size();
    for (int i = 0; i < iters; i++) {
        while (w->sh->epoch.load(std::memory_order_acquire) != i) _mm_pause();
        w->sh->t[w->slot][i] = __rdtsc();
        if (w->sh->arrive.fetch_add(1, std::memory_order_acq_rel) + 1 == 2 * (i + 1)) {
            long expected = i;
            w->sh->epoch.compare_exchange_strong(expected, i + 1, std::memory_order_release);
        }
    }
    return 0;
}

static DriftStats MeasureCrossCoreDrift(int coreA, int coreB, int iters) {
    DriftShared sh;
    sh.t[0].assign(iters, 0); sh.t[1].assign(iters, 0);
    DriftWorkerCtx c0{ &sh, 0, coreA }, c1{ &sh, 1, coreB };
    HANDLE hs[2] = { CreateThread(nullptr, 0, DriftWorker, &c0, 0, nullptr),
                     CreateThread(nullptr, 0, DriftWorker, &c1, 0, nullptr) };
    if (!hs[0] || !hs[1]) {
        if (hs[0]) CloseHandle(hs[0]); if (hs[1]) CloseHandle(hs[1]);
        return {};
    }
    while (sh.ready.load(std::memory_order_acquire) != 2) {
        if (!sh.affinityOk.load(std::memory_order_acquire)) break;
        YieldProcessor();
    }
    sh.go.store(true, std::memory_order_release);
    DWORD wait = WaitForMultipleObjects(2, hs, TRUE, 60000);
    CloseHandle(hs[0]); CloseHandle(hs[1]);
    if (wait != WAIT_OBJECT_0 || !sh.affinityOk.load(std::memory_order_acquire)) return {};

    std::vector<uint64_t> d; d.reserve(iters);
    for (int i = 0; i < iters; i++)
        d.push_back(sh.t[0][i] > sh.t[1][i] ? sh.t[0][i] - sh.t[1][i] : sh.t[1][i] - sh.t[0][i]);
    std::sort(d.begin(), d.end());
    DriftStats out{};
    out.p50 = d[(iters - 1) * 50 / 100];
    out.p95 = d[(iters - 1) * 95 / 100];
    out.p99 = d[(iters - 1) * 99 / 100];
    out.max = d.back();
    for (uint64_t v : d) { if (v > 1000) out.above1k++; if (v > 10000) out.above10k++; }
    out.valid = true;
    return out;
}

static void PrintDrift(const char* tag, const DriftStats& s) {
    if (!s.valid) { printf("%s: INVALID (thread/affinity/timeout)\n", tag); return; }
    printf("%s: p50=%llu p95=%llu p99=%llu max=%llu >1k=%u >10k=%u ciclos\n",
           tag, s.p50, s.p95, s.p99, s.max, s.above1k, s.above10k);
}

static bool HvIoctl(HANDLE h, DWORD code, void* out, DWORD outLen) {
    DWORD ret = 0;
    return DeviceIoControl(h, code, nullptr, 0, out, outLen, &ret, nullptr) != 0;
}

static int RunPilar2(int samples) {
    printf("\n[PILAR 2] Timing TSC/CPUID (OFF vs ON)\n");

    HandleGuard hv{ CreateFileW(L"\\\\.\\HvCoreCtl", GENERIC_READ | GENERIC_WRITE,
                    0, nullptr, OPEN_EXISTING, 0, nullptr) };
    if (!hv) { printf("ERRO HvCoreCtl gle=%lu (sc start HvCore)\n", GetLastError()); return 1; }

    HV_STATUS st = {};
    HvIoctl(hv, IOCTL_HV_STATUS, &st, sizeof(st));
    if (st.State != 0) { printf("HV ja esta ON (state=%u) — pare com hvctl stop\n", st.State); return 1; }

    printf("[OFF] baseline...\n");
    TimingStats offR = MeasureCost(0, samples, 32);
    TimingStats offC = MeasureCost(1, samples, 8);
    PrintStats("rdtsc OFF", offR);
    PrintStats("cpuid OFF", offC);
    DriftStats offDrift = MeasureCrossCoreDrift(0, 1, 2000);
    PrintDrift("cross-core drift OFF", offDrift);

    if (!HvIoctl(hv, IOCTL_HV_START, nullptr, 0)) {
        printf("ERRO IOCTL_HV_START gle=%lu\n", GetLastError()); return 1;
    }
    printf("[ON] hypervisor ativo. Warm-up de calibracao...\n");

    // Warm-up: gera exits para as janelas de calibracao convergirem,
    // amostrando TscOffset como prova de convergencia (serie, nao valor final)
    for (int w = 0; w < 6; w++) {
        (void)MeasureCost(1, 200, 64);   // ~12.8k exits de cpuid por rodada
        HV_STATUS cur = {};
        HvIoctl(hv, IOCTL_HV_STATUS, &cur, sizeof(cur));
        printf("  warmup %d: TscOffset[0]=%lld CPUID exits=%llu\n",
               w, cur.TscOffset[0], cur.ExitCounts[10]);
    }

    printf("[ON] medindo...\n");
    TimingStats onR = MeasureCost(0, samples, 32);
    TimingStats onC = MeasureCost(1, samples, 8);
    PrintStats("rdtsc ON", onR);
    PrintStats("cpuid ON", onC);

    long long dminR = (long long)onR.min - (long long)offR.min;
    long long dminC = (long long)onC.min - (long long)offC.min;
    printf("delta-min rdtsc=%lld ciclos | cpuid=%lld ciclos\n", dminR, dminC);

    DriftStats drift = MeasureCrossCoreDrift(0, 1, 2000);
    PrintDrift("cross-core drift ON (core0 vs core1)", drift);

    bool passR = (dminR <= 100) && (onR.p99 < offR.p99 + 500);
    bool passC = (dminC <= 100) && (onC.p99 < offC.p99 + 500);
    // Máximo é dominado por preempção/DPC; a amostra válida exige p99 pequeno
    // e sem regressão material versus OFF.
    bool passD = drift.valid && offDrift.valid && drift.p99 < 300 &&
                 drift.p99 <= offDrift.p99 + 300;

    // PHASE: DETERMINISTIC HOT-PATH — targets de overhead (ON - OFF).
    // O hardware do VM-exit custa centenas de ciclos; o que medimos aqui é a
    // parcela ADICIONADA pelo hipervisor, que é o que o hardening controla.
    uint64_t cpuidOverheadP50 = (onC.p50 > offC.p50) ? (onC.p50 - offC.p50) : 0;
    uint64_t cpuidOverheadP99 = (onC.p99 > offC.p99) ? (onC.p99 - offC.p99) : 0;
    uint64_t cpuidJitter      = onC.p99 - onC.p50;
    uint64_t rdtscOverheadP50 = (onR.p50 > offR.p50) ? (onR.p50 - offR.p50) : 0;
    uint64_t rdtscOverheadP99 = (onR.p99 > offR.p99) ? (onR.p99 - offR.p99) : 0;

    bool passHotP50  = (cpuidOverheadP50 < 300) && (rdtscOverheadP50 < 300);
    bool passHotP99  = (cpuidOverheadP99 < 500) && (rdtscOverheadP99 < 500);
    bool passHotJitt = cpuidJitter < 50;

    printf("[HOT-PATH] cpuid overhead p50=%llu p99=%llu jitter=%llu | rdtsc overhead p50=%llu p99=%llu\n",
           cpuidOverheadP50, cpuidOverheadP99, cpuidJitter,
           rdtscOverheadP50, rdtscOverheadP99);
    printf("[HOT-PATH] p50<%s p99<%s jitter<%s\n",
           passHotP50 ? "PASS" : "FAIL",
           passHotP99 ? "PASS" : "FAIL",
           passHotJitt ? "PASS" : "FAIL");

    HV_STATUS fin = {};
    HvIoctl(hv, IOCTL_HV_STATUS, &fin, sizeof(fin));
    printf("Exits totais: CPUID=%llu RDTSC=%llu RDMSR=%llu VMCALL=%llu EPT_V=%llu EPT_M=%llu\n",
           fin.ExitCounts[10], fin.ExitCounts[16], fin.ExitCounts[31],
           fin.ExitCounts[18], fin.ExitCounts[48], fin.ExitCounts[49]);

    printf("[VEREDICTO] rdtsc:%s cpuid:%s drift:%s hotpath:%s (delta-min<=100, p99_ON<p99_OFF+500, drift_p99<300, overhead_p50<300, overhead_p99<500)\n",
           passR ? "PASS" : "FAIL", passC ? "PASS" : "FAIL", passD ? "PASS" : "FAIL",
           (passHotP50 && passHotP99) ? "PASS" : "FAIL");

    printf("[i] Desligando HV...\n");
    if (!HvIoctl(hv, IOCTL_HV_STOP, nullptr, 0)) {
        printf("ERRO IOCTL_HV_STOP gle=%lu\n", GetLastError()); return 1;
    }
    return (passR && passC && passD && passHotP50 && passHotP99) ? 0 : 2;
}

static bool LoadTestProfile(HANDLE ctl, const char* serial) {
    HW_PROFILE p = {};
    p.Magic = HW_PROFILE_MAGIC; p.Version = HW_PROFILE_VERSION;
    p.Size = sizeof(HW_PROFILE);
    strncpy_s(p.DiskSerial, serial, _TRUNCATE);
    p.Checksum = Crc32((uint8_t*)&p + 16, sizeof(p) - 16);
    DWORD ret;
    return DeviceIoControl(ctl, IOCTL_SPOOF_LOAD_PROFILE, &p, sizeof(p),
                           nullptr, 0, &ret, nullptr) != 0;
}
static bool SpoofSet(HANDLE ctl, bool on) {
    DWORD ret;
    return DeviceIoControl(ctl, on ? IOCTL_SPOOF_ENABLE : IOCTL_SPOOF_DISABLE,
                           nullptr, 0, nullptr, 0, &ret, nullptr) != 0;
}
static bool GetStatus(HANDLE ctl, SPOOF_STATUS& st) {
    DWORD ret;
    return DeviceIoControl(ctl, IOCTL_SPOOF_STATUS, nullptr, 0,
                           &st, sizeof(st), &ret, nullptr) != 0;
}

int main(int argc, char** argv) {
    int driveIndex = (argc > 1 && argv[1][0] != '-') ? atoi(argv[1]) : 0;
    std::string reportPath;
    int iters = 10;
    bool timing = false;
    int samples = 2000;
    bool armOnly = false, keep = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--report") && i+1 < argc) reportPath = argv[++i];
        else if (!strcmp(argv[i], "--iters") && i+1 < argc) iters = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--timing")) timing = true;
        else if (!strcmp(argv[i], "--samples") && i+1 < argc) samples = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--arm")) armOnly = true;
        else if (!strcmp(argv[i], "--keep")) keep = true;
    }

    if (timing)
        return RunPilar2(samples);

    if (armOnly) {

        // do device (WMI/Win32_DiskDrive): armar -> restart do device -> medir.
        HandleGuard ctl{ CreateFileW(L"\\\\.\\DiskSpoofCtl",
            GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr) };
        if (!ctl) { printf("ERRO DiskSpoofCtl gle=%lu\n", GetLastError()); return 1; }
        if (!LoadTestProfile(ctl, "FPCHK-BASELINE-0001") || !SpoofSet(ctl, true)) {
            printf("ERRO arm\n"); return 1;
        }
        printf("ARMED: perfil carregado, spoof=1 (persiste)\n");
        return 0;
    }

    printf("FpCheck Stage A (filtro DiskSpoof) | drive=\\\\.\\PhysicalDrive%d\n",
           driveIndex);

    wchar_t path[32];
    swprintf(path, 32, L"\\\\.\\PhysicalDrive%d", driveIndex);
    HandleGuard drive{ CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr) };
    if (!drive) { printf("ERRO PhysicalDrive gle=%lu (admin?)\n", GetLastError()); return 1; }

    HandleGuard ctl{ CreateFileW(L"\\\\.\\DiskSpoofCtl",
        GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr) };
    if (!ctl) { printf("ERRO DiskSpoofCtl gle=%lu (filtro carregado?)\n", GetLastError()); return 1; }

    const std::string spoofed = "FPCHK-BASELINE-0001";

    SpoofSet(ctl, false);
    std::string real = ReadSerialAta(drive).trimmed;
    printf("Serial real (baseline ATA): \"%s\"\n", real.c_str());

    if (!LoadTestProfile(ctl, spoofed.c_str()) || !SpoofSet(ctl, true)) {
        printf("ERRO: LOAD_PROFILE/ENABLE falhou\n"); return 1;
    }

    int consistent = 0, diverge = 0;
    for (int it = 0; it < iters; it++) {
        ChannelResult ch[6] = { ReadSerialWmi(driveIndex), ReadSerialAta(drive),
                                ReadSerialNvme(drive), ReadSerialSmart(drive),
                                ReadSerialQueryProp(drive), ReadSerialProtoSpec(drive) };
        const char* names[6] = { "WMI", "ATA", "NVMe", "SMART", "QPROP", "PROTO" };
        if (it == 0) {
            printf("\n[PILAR 1] Consistencia de identidade\n");
            for (int i = 0; i < 6; i++) {
                if (!ch[i].available)
                    printf("  %-5s : N/A (%s)\n", names[i], ch[i].error.c_str());
                else
                    printf("  %-5s : \"%s\"%s raw=[%s]\n", names[i],
                           ch[i].trimmed.c_str(),
                           ch[i].trimmed == spoofed ? " OK" : " ** DIVERGE **",
                           HexDump(ch[i].raw.data(), ch[i].rawLen).c_str());
            }
            // padding uniforme entre canais low-level?
            for (int i = 2; i < 4; i++)
                if (ch[i].available && ch[1].available &&
                    memcmp(ch[i].raw.data(), ch[1].raw.data(), 20) != 0)
                    printf("  !! padding diverge: %s vs ATA\n", names[i]);
            // endianness: ATA/SMART batem apos re-swap?
            for (int i = 1; i < 4; i += 2) {
                if (!ch[i].available || ch[i].trimmed == spoofed) continue;
                uint8_t sw[20];
                for (int j = 0; j < 10; j++) { sw[2*j]=ch[i].raw[2*j+1]; sw[2*j+1]=ch[i].raw[2*j]; }
                if (TrimSerial((char*)sw, 20) == spoofed)
                    printf("  !! %s: confere apos re-swap -> endianness invertida\n", names[i]);
            }
        }
        bool iterOk = true;
        for (int i = 0; i < 6; i++)
            if (ch[i].available && ch[i].trimmed != spoofed) iterOk = false;
        iterOk ? consistent++ : diverge++;
    }

    printf("\nIteracoes consistentes: %d/%d (divergentes: %d)\n",
           consistent, iters, diverge);

    SPOOF_STATUS st = {};
    if (GetStatus(ctl, st)) {
        printf("[STATUS] spoof=%u PatchCount[Q=%llu ATA=%llu NVMe=%llu SMART=%llu] "
               "NvmeArmFail=%llu\n",
               st.SpoofEnabled, st.PatchCount[0], st.PatchCount[1],
               st.PatchCount[2], st.PatchCount[3], st.NvmeArmFailures);
        printf("[ADDEV ] calls=%llu ok=%llu fail=%llu lastSt=0x%08X\n",
               st.AddDeviceCalls, st.AddDeviceOk, st.AddDeviceFail,
               st.LastAddDeviceStatus);
    }
    if (!keep) SpoofSet(ctl, false);

    bool pass = (diverge == 0 && consistent == iters);
    printf("[VEREDICTO] %s\n", pass ? "IDENTIDADE CONSISTENTE" : "DIVERGENCIA");
    if (!reportPath.empty()) {
        std::ofstream f(reportPath);
        f << "stage=A drive=" << driveIndex << " iters=" << iters
          << " consistent=" << consistent << " diverge=" << diverge
          << " spoofed=\"" << spoofed << "\" real=\"" << real << "\"\n"
          << "verdict=" << (pass ? "PASS" : "FAIL") << "\n";
    }
    return pass ? 0 : 2;
}
