#include <intrin.h>
#include <cstdio>
#include <cstring>

int main()
{
    int regs[4] = {};
    char vendor[13] = {};

    __cpuid(regs, 0);
    std::memcpy(vendor + 0, &regs[1], 4);
    std::memcpy(vendor + 4, &regs[3], 4);
    std::memcpy(vendor + 8, &regs[2], 4);
    std::printf("vendor=%s max_basic=0x%08X\n", vendor, (unsigned)regs[0]);

    __cpuid(regs, 1);
    std::printf("leaf1_ecx=0x%08X hypervisor=%u\n",
                (unsigned)regs[2], ((unsigned)regs[2] >> 31) & 1U);

    __cpuid(regs, 0x40000000);
    char hypervisor[13] = {};
    std::memcpy(hypervisor + 0, &regs[1], 4);
    std::memcpy(hypervisor + 4, &regs[2], 4);
    std::memcpy(hypervisor + 8, &regs[3], 4);
    std::printf("hypervisor_vendor=%s max_hv=0x%08X\n",
                hypervisor, (unsigned)regs[0]);

    __cpuid(regs, 0x80000000);
    std::printf("max_extended=0x%08X\n", (unsigned)regs[0]);
    __cpuid(regs, 0x80000001);
    std::printf("ext1_ecx=0x%08X svm=%u\n",
                (unsigned)regs[2], ((unsigned)regs[2] >> 2) & 1U);
    __cpuid(regs, 0x8000000A);
    std::printf("svm_revision=%u asids=%u svm_features_edx=0x%08X npt=%u\n",
                (unsigned)regs[0] & 0xFFU, (unsigned)regs[1],
                (unsigned)regs[3], (unsigned)regs[3] & 1U);
    return 0;
}
