#!/usr/bin/env python3
"""Structural safety gate for the Phase C single-CPU SVM probe."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def text(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def function_body(source: str, signature: str) -> str:
    """Return one C function definition body using balanced braces."""
    search_from = 0
    while True:
        start = source.index(signature, search_from)
        brace = source.index("{", start)
        semicolon = source.find(";", start, brace)
        if semicolon == -1:
            break
        search_from = start + len(signature)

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
driver = text("hvcore/driver_phaseC.c")
lifecycle = text("hvcore/lifecycle_phaseC.c")
svm = text("hvcore/svm_phaseC.c")
asm = text("hvcore/svm/svm_arch.asm")
types_h = text("hvcore/inc/core/hvcore_types.h")
client = text("client/hvctl_phaseC.c")

# Old clients sent an empty launch IOCTL. The new ABI must require an explicit,
# versioned probe request and arm token before any SVM state is changed.
for token in (
    "HVLAB_PHASEC_LAUNCH_REQUEST",
    "HVLAB_PHASEC_LAUNCH_RESULT",
    "HVLAB_PHASEC_MODE_PROBE_ONLY",
    "HVLAB_PHASEC_ARM_TOKEN",
    "HVLAB_PHASEC_STAGE_PRE_VMRUN",
    "HVLAB_PHASEC_STAGE_RESTORE_DONE",
):
    assert token in abi, f"missing fail-closed ABI token: {token}"

launch_body = driver.split("case HVLAB_IOCTL_LAUNCH:", 1)[1].split(
    "case HVLAB_IOCTL_TEST_SUPPORT:", 1
)[0]
assert launch_body, "cannot locate Phase C launch IOCTL"
for token in ("sizeof(HVLAB_PHASEC_LAUNCH_REQUEST)", "HVLAB_PHASEC_ARM_TOKEN", "HvProbeCpu"):
    assert token in launch_body, f"launch IOCTL is not fail-closed: {token}"
assert "HvStart(" not in launch_body, "legacy all-CPU HvStart remains reachable"
assert "HvStop(" not in launch_body, "probe must restore natively without HvStop"

# Probe lifecycle is serialized and pinned to exactly one requested non-BSP CPU.
assert "NTSTATUS HvProbeCpu(" in lifecycle
assert "InterlockedCompareExchange" in lifecycle
assert "KeSetSystemGroupAffinityThread" in lifecycle
assert "KeRevertToUserGroupAffinityThread" in lifecycle
assert "KeIpiGenericCall" not in lifecycle, "Phase C must not rendezvous all CPUs"
assert "TargetCpu == 0" in lifecycle or "targetCpu == 0" in lifecycle, "BSP must be rejected"

# The probe guest performs one VMMCALL and cannot fall through into Windows.
probe_guest = re.search(r"SvmAsmProbeGuest\s+PROC(?P<body>.*?)SvmAsmProbeGuest\s+ENDP", asm, re.DOTALL)
assert probe_guest, "missing dedicated probe guest"
probe_body = probe_guest.group("body")
assert "0D9h" in probe_body, "probe must execute VMMCALL"
assert "ud2" in probe_body.lower(), "probe must fail closed after VMMCALL"
assert "cpuid" not in probe_body.lower(), "first probe must have exactly one expected exit"
assert "rdmsr" not in probe_body.lower(), "first probe must have exactly one expected exit"

# Probe and persistent-eject stacks have different frame sizes and must never
# share one native-return epilogue.
for label in ("SvmProbeNativeReturn:", "SvmEjectNativeReturn:"):
    assert label in asm, f"missing distinct native-return label: {label}"
assert "SVM_ACTION_PROBE_RETURN" in asm
assert "SVM_ACTION_PROBE_RETURN" in svm

probe_epilogue = asm.split("SvmProbeNativeReturn:", 1)[1].split("SvmEjectNativeReturn:", 1)[0]
eject_epilogue = asm.split("SvmEjectNativeReturn:", 1)[1].split("SvmAsmLaunchGuest ENDP", 1)[0]
assert len(re.findall(r"^\s*pop\s+r", probe_epilogue, re.MULTILINE)) == 15, "probe frame must pop 15 GPRs"
assert len(re.findall(r"^\s*pop\s+r", eject_epilogue, re.MULTILINE)) == 8, "eject frame must pop 8 GPRs"

# Phase C VMCB enters the dedicated probe, intercepts only the transparent
# CPUID/MSR plumbing plus the mandatory VMRUN/VMMCALL pair, and records bounded
# in-memory telemetry.
assert "vmcb->State.Rip = InterlockedCompareExchange(&g_TpmValidationMode" in svm
assert "? (UINT64)SvmTpmProbeGuest" in svm
assert ": (UINT64)SvmAsmProbeGuest" in svm
prepare = svm.split("UINT64 SvmPrepareLaunch", 1)[1].split("static VOID SvmRecordRestoreLatency", 1)[0]
for token in ("SVM_INTERCEPT1_CPUID", "SVM_INTERCEPT1_MSR_PROT"):
    assert token in prepare, f"missing transparent intercept: {token}"
assert "SVM_INTERCEPT1_HLT" not in prepare
for token in ("ExitInfo1", "ExitInfo2", "ProbeGuestRip", "ProbeFinalStatus", "HVLAB_PHASEC_STAGE_VMEXIT"):
    assert token in types_h or token in svm or token in lifecycle, f"missing probe telemetry: {token}"

# VMEXIT and root/launch callbacks are bounded: they never allocate, wait, or
# call pageable routines. Logging is confined to the terminal failure path.
for signature in (
    "UINT32 SvmRootEnter(",
    "UINT32 SvmLaunch(",
    "UINT64 SvmPrepareLaunch(",
    "BOOLEAN SvmPrepareNativeReturn(",
    "ULONG HvSvmDispatchExitFast(",
    "ULONG HvSvmDispatchExitFailure(",
):
    body = function_body(svm, signature)
    for forbidden in (
        "ExAllocatePool",
        "MmAllocate",
        "KeWaitFor",
        "KeDelayExecutionThread",
        "Zw",
    ):
        assert forbidden not in body, f"{signature} contains unsafe {forbidden}"

fast = function_body(svm, "ULONG HvSvmDispatchExitFast(")
for forbidden in ("KdPrint", "DbgPrint", "g_Hv", "Interlocked"):
    assert forbidden not in fast, f"fast dispatcher contains {forbidden}"
assert "SvmFastResume" in fast and "SvmFastSlow" in fast
failure = function_body(svm, "ULONG HvSvmDispatchExitFailure(")
assert "code == SVM_EXIT_VMMCALL" in failure
assert "SVM_ACTION_PROBE_RETURN" in failure
assert "HV_ACTION_EJECT" not in failure, "async eject must be unreachable in probe mode"
eject = function_body(svm, "VOID SvmEject(")
# Fase R1: SvmEject virou o caminho real de eject de guests residentes.
# O contrato fail-closed continua: ele so age num vCPU com root ativo e so e
# alcancavel pelo DPC de teardown residente (HvResidentEjectDpc) — nunca pelo
# worker de probe sincrono, que continua VMRUN->VMMCALL->native return.
assert "p->RootActive" in eject, "SvmEject must be guarded by RootActive"
assert "SvmAsmEject(vcpu)" in eject, "SvmEject must issue the eject VMMCALL"
eject_dpc = function_body(lifecycle, "static VOID HvResidentEjectDpc(")
assert "g_Hal->Eject(v)" in eject_dpc, "resident teardown must call Hal->Eject"
worker_body = function_body(lifecycle, "ULONG_PTR HvMultiCpuWorker(")
assert "Eject(" not in worker_body, "probe worker must never eject"

# STGI is itself an SVM instruction, so it must execute before clearing
# EFER.SVME.  IF remains clear across this narrow window and the asm epilogue
# restores native RFLAGS after SVME and ownership are restored.
restore = function_body(svm, "BOOLEAN SvmPrepareNativeReturn(")
hsave_restore = restore.index("p->OriginalHsavePa")
efer_restore = restore.index("p->OriginalEfer")
root_inactive = restore.index("p->RootActive = FALSE")
stgi = restore.index("SvmAsmStgi")
disable = restore.index("_disable")
assert hsave_restore < disable < stgi < efer_restore < root_inactive, "unsafe SVM restore ordering"

root_enter = function_body(svm, "UINT32 SvmRootEnter(")
assert "__readmsr(MSR_AMD_VM_HSAVE_PA)" in root_enter
assert "__readmsr(MSR_AMD_EFER)" in root_enter
assert root_enter.count("p->OriginalHsavePa") >= 2, "RootEnter lacks HSAVE rollback"
assert root_enter.count("p->OriginalEfer") >= 3, "RootEnter lacks EFER verification/rollback"

assert '"probe"' in client
assert "HVLAB_PHASEC_ARM_TOKEN" in client
assert '"launch"' in client
assert "DefaultLaunchBitmap" in client
assert "launch bitmap must select APs and exclude CPU0" in client

print("Phase C fail-closed probe structural gate: PASS")
