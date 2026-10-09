#!/usr/bin/env python3
"""Structural gate for resident SVM lifecycle (Fase R1).

R1 makes HvCore_v2 a resident hypervisor: after VMRUN the CPU continues as
guest (SvmGuestEntry) and only returns to native via an eject VMMCALL
(SVM_HV_HCALL_EJECT) issued from a DPC at teardown. This gate pins the ABI,
the asm contract, the dispatcher paths and the lifecycle wiring.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def text(rel: str) -> str:
    path = ROOT / rel
    assert path.is_file(), f"missing {rel}"
    return path.read_text(encoding="utf-8")


def function_body(source: str, signature: str) -> str:
    """Return one C function body using balanced braces."""
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace + 1:index]
    raise AssertionError(f"unterminated function: {signature}")


abi = text("hvcore/inc/abi/hvlab_ioctl.h")
hal = text("hvcore/hal_phaseC.c")
hv_svm = text("hvcore/inc/hv_svm.h")
asm_built = text("hvcore/svm/svm_arch.asm")   # assembled by build-phaseC-lab.bat
asm_mirror = text("hvcore/hal/svm_arch.asm")  # kept in sync manually
svm = text("hvcore/svm_phaseC.c")
lifecycle = text("hvcore/lifecycle_phaseC.c")
driver = text("hvcore/driver_phaseC.c")
client = text("client/hvctl_phaseC.c")

# ABI: resident mode + stages
assert "HVLAB_PHASEC_MODE_RESIDENT" in abi, "missing MODE_RESIDENT"
assert "HVLAB_PHASEC_STAGE_RESIDENT" in abi, "missing STAGE_RESIDENT"
assert "HVLAB_PHASEC_STAGE_EJECTED" in abi, "missing STAGE_EJECTED"

# NPT identity must cover high MMIO (bugcheck 0x48565231 @ GPA 0xFBFFFE0090):
# HvHalNptCreate must extend coverage to the CPU physical address width.
npt_create = function_body(hal, "PEPT_STATE HvHalNptCreate(VOID)\n{")
assert "__cpuid(cpuInfo, 0x80000008)" in npt_create, \
    "NPT identity must extend to physBits (high MMIO coverage)"
assert "HV_HAL_NPT_MAX_GPA" in npt_create

# hv_svm.h: eject magic, per-vCPU arm flag, prototypes
assert "SVM_HV_HCALL_EJECT" in hv_svm, "missing SVM_HV_HCALL_EJECT"
assert "0x00314A454D4D5648ULL" in hv_svm, "eject magic value changed"
assert "UINT32 ResidentLaunch;" in hv_svm, "SVM_VCPU missing ResidentLaunch"
assert "UINT32 ResidentActive;" in hv_svm, "SVM_VCPU missing ResidentActive"
assert "BOOLEAN SvmAsmEject(" in hv_svm, "missing SvmAsmEject prototype"
assert "VOID SvmArmResidentLaunch(" in hv_svm, "missing SvmArmResidentLaunch"

# asm (both copies): SvmAsmEject must load the magic before VMMCALL
for name, source in (("svm/svm_arch.asm", asm_built),
                     ("hal/svm_arch.asm", asm_mirror)):
    eject = source[source.index("SvmAsmEject PROC"):source.index("SvmAsmEject ENDP")]
    assert "00314A454D4D5648h" in eject, f"{name}: eject magic not loaded"
    assert "0Fh, 01h, 0D9h" in eject, f"{name}: VMMCALL missing"
    assert eject.index("00314A454D4D5648h") < eject.index("0Fh, 01h, 0D9h"), \
        f"{name}: magic must be loaded before VMMCALL"

# svm_phaseC.c: resident launch uses the continuation RIP
prepare = function_body(svm, "UINT64 SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip)\n{")
assert "p->ResidentLaunch" in prepare, "SvmPrepareLaunch ignores ResidentLaunch"
assert "vmcb->State.Rip = guestRip" in prepare, "resident guestRip not used"

# fast dispatcher: FLUSH VMMCALL resumes, everything else degrades to slow
dispatch = function_body(svm, "ULONG HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu)\n{")
assert "SVM_EXIT_VMMCALL" in dispatch, "fast dispatcher lacks VMMCALL case"
assert "SVM_HV_HCALL_FLUSH" in dispatch, "flush hypercall not fast-pathed"
assert "SvmFastResume" in dispatch and "SvmFastSlow" in dispatch

# slow/failure dispatcher: EJECT magic -> NATIVE_RETURN terminal action
assert "SVM_FAILURE_REASON_EJECT" in svm, "missing eject failure reason"
failure = function_body(svm, "ULONG HvSvmDispatchExitFailure(PGUEST_REGS regs, PVCPU vcpu)\n{")
assert "SVM_HV_HCALL_EJECT" in failure, "failure dispatcher lacks eject magic"
assert "SVM_ACTION_NATIVE_RETURN" in failure, "eject must end in NATIVE_RETURN"
# Dead-frame fix: unrecoverable exit on a resident CPU must bugcheck (fail-loud
# with a dump), never LAUNCH_FAIL into the already-returned launch frame.
assert "KeBugCheckEx(HV_BUGCHECK_RESIDENT_EXIT" in failure, \
    "resident unrecoverable exit must bugcheck, not restore a dead frame"
assert "p->ResidentActive" in dispatch, "fast dispatcher must know residency"
# Native return clears residency so later exits may use frames again.
native = function_body(svm, "BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu)\n{")
assert "p->ResidentActive = 0" in native, "native return must clear residency"

# watchdog: two-stage (eject at DISPATCH, then bugcheck), armed BEFORE launch
assert "HV_RESIDENT_WD_EJECT_SECONDS" in lifecycle
assert "HV_RESIDENT_WD_BUGCHECK_SECONDS" in lifecycle
assert "HV_BUGCHECK_WATCHDOG_STUCK" in lifecycle
assert "HvWatchdogEjectDpc" in lifecycle and "HvWatchdogBugcheckDpc" in lifecycle
assert "KeSetTimer" in lifecycle

# SvmEject is real: calls SvmAsmEject, never __assume(0)
eject_c = function_body(svm, "VOID SvmEject(PVCPU vcpu)")
assert "SvmAsmEject(vcpu)" in eject_c, "SvmEject does not call SvmAsmEject"
assert "__assume(0)" not in eject_c, "SvmEject still a stub"

# SvmArmResidentLaunch sets the flag
arm = function_body(svm, "VOID SvmArmResidentLaunch(PVCPU vcpu)")
assert "p->ResidentLaunch = 1" in arm, "arm does not set ResidentLaunch"

# lifecycle: resident worker path + DPC eject teardown
assert "HvEjectAllResidentCpus" in lifecycle, "missing eject-all helper"
worker = function_body(lifecycle, "ULONG_PTR HvMultiCpuWorker(")
assert "SvmArmResidentLaunch" in worker, "worker never arms resident launch"
assert "HVLAB_PHASEC_MODE_RESIDENT" in worker
eject_all = function_body(lifecycle, "static ULONG HvEjectAllResidentCpus(VOID)\n{")
assert "KeInsertQueueDpc" in eject_all, "eject-all must queue a DPC per CPU"
assert "KeSetTargetProcessorDpc" in eject_all, "DPC must target the vCPU's CPU"
stop = function_body(lifecycle, "NTSTATUS HvStopMultiCpu(")
assert "HvEjectAllResidentCpus" in stop, "stop must eject resident CPUs first"
assert "STATUS_UNSUCCESSFUL" in stop, "stop must fail-closed on stuck eject"
assert "HvCancelResidentWatchdog" in lifecycle, "missing watchdog cancel"
assert "HvArmResidentWatchdog" in stop, "stuck branch must re-arm watchdog"
assert "HVLAB_PHASEC_STAGE_EJECTED" in lifecycle
start = function_body(lifecycle, "NTSTATUS HvStartMultiCpu(")
assert "HVLAB_PHASEC_MODE_RESIDENT" in start, "start ignores resident mode"
assert "HvArmResidentWatchdog" in start, "resident start must arm watchdog"
assert start.index("HvArmResidentWatchdog") < start.index("HvMultiCpuWorker"), \
    "watchdog must arm BEFORE any VMRUN"

# driver accepts resident mode in LAUNCH v2
assert "HVLAB_PHASEC_MODE_RESIDENT" in driver, "driver rejects MODE_RESIDENT"

# hvctl: launch resident [bitmap]
assert '"resident"' in client, "hvctl lacks resident subcommand"
assert "HVLAB_PHASEC_MODE_RESIDENT" in client, "hvctl never passes MODE_RESIDENT"
assert "UINT32 mode" in client, "LaunchBitmap not parametrized by mode"

# bench heartbeat: per-CPU stall -> bugcheck (dump), armed at DriverEntry,
# stopped at unload before the image can go away
assert "HvBenchHeartbeatStart" in lifecycle and "HvBenchHeartbeatStop" in lifecycle
assert "HV_BUGCHECK_CPU_STALL" in lifecycle
assert "KeFlushQueuedDpcs" in lifecycle, "unload must drain heartbeat DPCs"
driver_entry = driver[driver.index("NTSTATUS DriverEntry"):]
assert "HvBenchHeartbeatStart();" in driver_entry, "heartbeat must arm at load"
unload = function_body(driver, "VOID HvPhaseCUnload(_In_ PDRIVER_OBJECT DriverObject)\n{")
assert "HvBenchHeartbeatStop();" in unload, "heartbeat must stop at unload"
assert unload.index("HvBenchHeartbeatStop();") < unload.index("HvStopMultiCpu();"), \
    "heartbeat must stop before teardown"

print("Phase C resident lifecycle (R1) structural gate: PASS")
