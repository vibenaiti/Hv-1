#include <stdio.h>
#include <stddef.h>
#include "core/hvcore_types.h"
#include "hv_svm.h"

#define P(f) printf("%-32s 0x%06zx\n", #f, offsetof(HV_GLOBAL, f))
#define Q(f) printf("SVM_VCPU.%-22s 0x%06zx\n", #f, offsetof(SVM_VCPU, f))

int main(void) {
    printf("sizeof(HV_GLOBAL)    0x%06zx\n", sizeof(HV_GLOBAL));
    P(Vcpus);
    P(PerCpuLastExitCode);
    P(PerCpuExitInFlight);
    P(PerCpuLastExitInfo1);
    P(PerCpuLastGuestRip);
    printf("sizeof(SVM_VCPU)     0x%06zx\n", sizeof(SVM_VCPU));
    Q(Vmcb);
    Q(VmcbPa);
    Q(HostSave);
    Q(HostSavePa);
    Q(Npt);
    Q(Msrpm);
    Q(MsrpmPa);
    Q(Iopm);
    Q(IopmPa);
    Q(OriginalEfer);
    Q(OriginalHsavePa);
    Q(LastExitCode);
    Q(VmrunCount);
    printf("VCPU.BackendPrivate   0x%06zx\n", offsetof(VCPU, BackendPrivate));
    printf("sizeof(VCPU)          0x%06zx\n", sizeof(VCPU));
    printf("VCPU.HostStack          0x%06zx\n", offsetof(VCPU, HostStack));
    printf("VCPU.CpuIndex           0x%06zx\n", offsetof(VCPU, CpuIndex));
    return 0;
}
