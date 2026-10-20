// t_cpuid_stealth.c — usermode CPUID stealth validation
// No driver required; just checks CPUID vectors that reveal a hypervisor/SVM.
// Returns 0 on PASS, 1 on FAIL, and prints a concise report.

#include <stdio.h>
#include <stdint.h>
#include <intrin.h>
#include <windows.h>

static void cpuidex(uint32_t leaf, uint32_t subleaf, int regs[4])
{
    __cpuidex(regs, (int)leaf, (int)subleaf);
}

int main(void)
{
    // Pin to CPU1 so we run under the virtualized CPU bitmap (0xFFE excludes CPU0).
    SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)2);

    printf("Running on processor %lu\n", GetCurrentProcessorNumber());

    int     r1[4] = {0};
    int     r80000001[4] = {0};
    int     r8000000A[4] = {0};
    int     r40000000[4] = {0};
    int     pass = 1;

    cpuidex(1, 0, r1);
    printf("CPUID.1.ECX = 0x%08X (hypervisor bit=%u)\n",
           (uint32_t)r1[2], (r1[2] >> 31) & 1);
    if ((r1[2] >> 31) & 1) {
        printf("FAIL: CPUID.1.ECX[31] hypervisor-present bit set\n");
        pass = 0;
    }

    cpuidex(0x80000001, 0, r80000001);
    printf("CPUID.80000001.ECX = 0x%08X (SVM bit=%u)\n",
           (uint32_t)r80000001[2], (r80000001[2] >> 2) & 1);
    // Fase 3 v0.31: SVM itself stays exposed (bare-metal BIOS enabled it);
    // we only hide synthetic hypervisor signatures.  Do NOT fail on SVM bit.

    cpuidex(0x8000000A, 0, r8000000A);
    printf("CPUID.8000000A = EAX:%08X EBX:%08X ECX:%08X EDX:%08X\n",
           (uint32_t)r8000000A[0], (uint32_t)r8000000A[1],
           (uint32_t)r8000000A[2], (uint32_t)r8000000A[3]);
    // SVM revision leaf is also allowed to be non-zero when SVM is available.

    cpuidex(0x40000000, 0, r40000000);
    printf("CPUID.40000000 = EAX:%08X EBX:%08X ECX:%08X EDX:%08X\n",
           (uint32_t)r40000000[0], (uint32_t)r40000000[1],
           (uint32_t)r40000000[2], (uint32_t)r40000000[3]);
    if (r40000000[0] != 0 || r40000000[1] != 0 ||
        r40000000[2] != 0 || r40000000[3] != 0) {
        printf("FAIL: CPUID.40000000 hypervisor vendor leaf non-zero\n");
        pass = 0;
    }

    if (pass) {
        printf("RESULT: PASS\n");
        return 0;
    }
    printf("RESULT: FAIL\n");
    return 1;
}
