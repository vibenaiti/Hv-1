// hvprobe.c — isolamento de instrumento (E2.0): dois payloads de UMA chamada cada.
// HvProbeVQ  : 1 x VirtualQuery  (sem ReadProcessMemory)
// HvProbeRPM : 1 x ReadProcessMemory(self) 8 bytes (sem VirtualQuery)
// Se qualquer um matar o cliente, a morte nao e' do scanner (loop/buffer) e sim da CHAMADA.
typedef unsigned long long u64;
typedef unsigned long u32;

typedef struct {
    void *BaseAddress; void *AllocationBase; u32 AllocationProtect;
    unsigned short PartitionId, Alignment; u64 RegionSize; u32 State, Protect, Type;
} MBI;

typedef struct {
    void *pVirtualQuery;       // 0x00
    void *pReadProcessMemory;  // 0x08
    u64 hSelf;                 // 0x10
    u64 target;                // 0x18  endereco alvo da sonda
    u64 calls;                 // 0x20
    u64 vq_result;             // 0x28
    u64 vq_state;              // 0x30
    u64 vq_protect;            // 0x38
    u64 vq_size;               // 0x40
    u64 rpm_ok;                // 0x48
    u64 rpm_nread;             // 0x50
    u64 rpm_value;             // 0x58
} PROBE;

__declspec(dllexport) u64 HvProbeVQ(PROBE *p) {
    MBI m;
    u64 got = ((u64(*)(void *, MBI *, u64))p->pVirtualQuery)((void *)p->target, &m, sizeof m);
    p->vq_result = got;
    p->vq_state = m.State; p->vq_protect = m.Protect; p->vq_size = m.RegionSize;
    p->calls++;
    return got;
}

__declspec(dllexport) u64 HvProbeRPM(PROBE *p) {
    u64 val = 0, nread = 0;
    int ok = (int)((int(*)(u64, void *, void *, u64, u64 *))p->pReadProcessMemory)(
        p->hSelf, (void *)p->target, &val, 8, &nread);
    p->rpm_ok = ok ? 1 : 0;
    p->rpm_nread = nread;
    p->rpm_value = val;
    p->calls++;
    return (u64)ok;
}