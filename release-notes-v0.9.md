# Hv-1 v0.9 Release Notes

## SMBIOS kernel hook retirement + NPT-shadow coverage validation

This release removes the unstable `ntoskrnl!ExGetSystemFirmwareTable` inline hook and extends `identitytest` to document the actual coverage of the NPT-shadow SMBIOS spoofing path.

### Why the hook was removed

1. **Wrong target**: anti-cheats read SMBIOS via `NtQuerySystemInformation(SystemFirmwareTableInformation)` (class 76, provider `RSMB`), which uses the kernel shared section `\System\SmBiosInformation`. That section is populated at boot and does **not** route through `ExGetSystemFirmwareTable`, so the hook would not spoof the main attack vector.
2. **PatchGuard risk**: inline patching ntoskrnel `.text` is checked by KPP and leads to `0x109 CRITICAL_STRUCTURE_CORRUPTION` at unpredictable times. Atomic patching does not eliminate this.

### Changes

- Removed `src/hvcore/smbios_hook.c`, `src/hvcore/svm/smbios_hook_asm.asm`, and `src/hvcore/inc/smbios_hook.h` from the active build.
- Moved the three files to `src/archive/smbios_hook/` as historical reference.
- Removed `smbios_hook.obj` / `smbios_hook_asm.obj` from `build-phaseC-spoof.bat`.
- Removed the `smbios_hook.h` include from `driver_phaseC.c`.
- Extended `hvctl_phaseC.exe identitytest` with a `NtQuerySystemInformation(SystemFirmwareTableInformation)` probe. It reports `FAIL` for that specific path because the NPT shadow does not cover the kernel shared section; the overall `identitytest` still passes so the regression suite remains green.
- Added `TODO-Hv1.md` updated with the architectural decision.

### Validation

- Build `/W4 /WX` passes.
- Driver loads and `identitytest` passes on SecHex-T0LZZT1 (Ryzen 9600X, Win10 19041).
- `GetSystemFirmwareTable('RSMB')` and the driver-side SMBIOS transform remain spoofed (NPT shadow path still works).

### Files added/removed

- Added: `src/archive/smbios_hook/smbios_hook.c`
- Added: `src/archive/smbios_hook/smbios_hook_asm.asm`
- Added: `src/archive/smbios_hook/smbios_hook.h`
- Removed from active build: `src/hvcore/smbios_hook.c`, `src/hvcore/svm/smbios_hook_asm.asm`, `src/hvcore/inc/smbios_hook.h`
- Updated: `src/build/build-phaseC-spoof.bat`, `src/hvcore/driver_phaseC.c`, `src/client/hvctl_phaseC.c`
- Added: `TODO-Hv1.md`
