from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
HIC_SOURCE = (ROOT / "src" / "hiccomm" / "hic_comm.c").read_text(encoding="utf-8")
HIC_HEADER = (ROOT / "src" / "hiccomm" / "hic_comm.h").read_text(encoding="utf-8")
HIC_BUILD = (ROOT / "src" / "build" / "build-hiccomm.bat").read_text(encoding="utf-8")
CORE_HEADER = (ROOT / "src" / "hvcore" / "inc" / "abi" / "hvlab_ioctl.h").read_text(encoding="utf-8")
CORE_SOURCE = (ROOT / "src" / "hvcore" / "driver_phaseC.c").read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"HIC Phase C bridge contract: FAIL: {message}")


require("HIC_SUPPORTED_COMMAND_COUNT       6" in HIC_HEADER,
        "supported command count must match the negotiated implementation")
for command in (
    "HIC_HC_CMD_GET_STATUS",
    "HIC_HC_CMD_GET_DIAGNOSTICS",
    "HIC_HC_CMD_GET_STATISTICS",
    "HIC_HC_CMD_SYNC_CLOCK",
    "HIC_HC_CMD_TSC_CALIBRATE",
    "HIC_HC_CMD_SESSION_CLOSE",
):
    require(f"output->SupportedCommands" in HIC_SOURCE and command in HIC_SOURCE,
            f"missing negotiated command {command}")

require("HicQueryCoreBridge(&bridge)" in HIC_SOURCE,
        "HIC commands must use the native Phase C bridge")
require("IOCTL_HV_HIC_BRIDGE_STATUS" in CORE_HEADER,
        "shared Phase C bridge IOCTL is missing")
require("case IOCTL_HV_HIC_BRIDGE_STATUS" in CORE_SOURCE,
        "canonical driver does not dispatch the bridge IOCTL")
require(r"out\hic_hypercall.obj" not in HIC_BUILD,
        "supported build must not link the legacy VMMCALL object")
require("/entry:FxDriverEntry" in HIC_BUILD,
        "KMDF bootstrap entry point is required")
require("/entry:DriverEntry" not in HIC_BUILD,
        "direct DriverEntry bypasses KMDF initialization")
require("HicAsmHypercall(" not in HIC_SOURCE,
        "supported HIC source still executes the legacy assembly hypercall")
require("WdfExecutionLevelPassive" in HIC_SOURCE,
        "kernel-to-kernel requests must run at PASSIVE_LEVEL")
require("WdfDeviceInitAssignName(DeviceInit, &deviceName)" in HIC_SOURCE,
        "the DOS compatibility link requires a named KMDF device")
require("WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered)" in HIC_SOURCE,
        "METHOD_BUFFERED requests must use explicit buffered I/O")
require("STATUS_NOT_SUPPORTED" not in HIC_SOURCE.split("NTSTATUS HicExecuteHypercall", 1)[1].split("NTSTATUS HicVerifyHypervisorPresence", 1)[0],
        "HIC execution is still globally fail-closed")

print("HIC Phase C native bridge contract: PASS")
