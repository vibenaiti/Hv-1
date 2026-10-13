# Hv-1 v0.8 Release Notes

## New: R1 multi-CPU freeze bisect harness

Adds a reproducible PowerShell test harness for the confirmed R1 exit-storm / NPT freeze path.

### Scripts
- `scripts/r1-bisect/r1-bisect.ps1`
  - Parametric bitmap (`0x2`, `0x6`, `0xE`, `0x3E`) residence-time and watchdog.
  - Background poller captures `vmexit/s` and `NPF/s` at configurable cadence.
  - Freeze detection by service stop or stall (VmExitCount unchanged for threshold seconds).
  - Optional process churn to perturb the scheduler.
  - Poller confined to CPU0 so it never competes with resident vCPUs.
  - Always cleans up: `phasef teardown` + `sc stop HvCore_v2`.
- `scripts/r1-bisect/r1-bisect-suite.ps1`
  - Runs the four canonical bitmaps sequentially and emits a single summary log.
- `scripts/r1-bisect/README.md`
  - Usage, parameters, output files and invariants.

### Validation
- Ran on SecHex-T0LZZT1 (Ryzen 9600X, Win10 19041) with `ResideSeconds=30` and `-Churn`.
- All four bitmaps completed without freeze/stall; poller logs captured vmexit/NPF rates.

### Notes
- This release contains no driver changes; it is a test/telemetry milestone.
- The SMBIOS kernel hook (`SMBIOS_KERNEL_HOOK_ENABLE`) remains intentionally disabled in the build because the original inline-hook caused instability. NPT-shadow SMBIOS spoofing continues to work.
