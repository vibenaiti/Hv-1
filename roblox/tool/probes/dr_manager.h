// dr_manager.h — metade FORA do processo: cria a secao, arma/desarma Dr0..Dr3 por thread, le os slots.
#pragma once
#include <windows.h>

#define DRD_MAGIC   0x52564E4956483121ULL
#define DRD_SHM     "Global\\hv1_dr"
#define DRD_SLOTS   4
#define DRD_SLOT_SZ 0x40
#define DRD_HDR_SZ  0x100

#pragma pack(push, 8)
struct DrSlotOut {
    unsigned long long hits, dr_index, addr, rcx, rdx, r8, r9, rip;
};
struct DrShmOut {
    unsigned long long magic, stage, veh_token, hits, err, veh_calls;
    unsigned long long last_code, last_npar, last_i0, last_i1;
    unsigned char pad[DRD_HDR_SZ - 0x50];
    DrSlotOut slots[DRD_SLOTS];
};
#pragma pack(pop)

// cria (ou abre) a secao que a DLL vai mapear; devolve a nossa vista
DrShmOut* DrdCreateShm(const char* name, HANDLE* out_map);
void      DrdDestroyShm(DrShmOut* view, HANDLE map);

// arma ate' 4 alvos (VA absoluto) em UMA thread; Dr7 = 0x55 (LE nos 4, R/W=00 exec, LEN=00 byte)
int DrdArmThread(DWORD tid, const unsigned long long* targets, int n);
// desarma os 4 DRs da thread
int DrdDisarmThread(DWORD tid);
// enumera as threads do processo (ate' max); devolve quantas
int DrdListThreads(DWORD pid, DWORD* tids, int max);