# Hv-1 v0.24 — PCI spoofing hardening (ECAM/NPT shadow)

## Summary
Expand PCI spoofing coverage from legacy I/O ports `0xCF8/0xCFC` to PCIe ECAM (Enhanced Configuration Access Mechanism) MMIO reads. A single 4KB NPT shadow page is installed at the target GPU's ECAM GPA and serves the spoofed 256-byte PCI config space, including VID/DID.

## Changes
- `src/hvcore/svm/pci_spoof.c`
  - Parse ACPI `MCFG` via `AuxKlibGetSystemFirmwareTable` to discover the ECAM physical base (lazy discovery on first profile sync so `AuxKlibInitialize()` is already done).
  - Build a 4KB non-paged shadow page from the active spoofed config-space cache.
  - Register/unregister the ECAM GPA with `NptShadowRegisterRegion(NPT_SHADOW_TYPE_PCI, ...)` in `HicPciSpoofSyncProfile`/`GlobalCleanup`.
  - Add `HicPciSpoofEcamRead()` diagnostic helper.
- `src/hvcore/inc/pci_spoof.h`
  - Extend `HIC_PCI_SPOOF_STATUS` with `EcamBase`, `EcamGpa`, `EcamShadowActive`.
  - Add `HIC_PCI_ECAM_READ_REQUEST`/`RESULT` and `HicPciSpoofEcamRead` declaration.
- `src/hvcore/smbios.c`
  - Replace `NptShadowUnregisterAll()` with `NptShadowUnregisterRegion(g_SmbiosShadowGpa)` so PCI ECAM and SMBIOS shadow regions coexist.
- `src/hvcore/inc/abi/hvlab_ioctl.h` + `src/hvcore/driver_phaseC.c`
  - Add `HVLAB_IOCTL_PCI_ECAM_READ` IOCTL and kernel handler.
  - Extend `HVLAB_PCI_SPOOF_STATUS` with ECAM fields.
- `src/client/hvctl_phaseC.c`
  - Add `pci-ecam-read <offset>` command and update `pci-status` output.

## Validation
- `hvctl_phaseC.exe pci-status` reports `enabled=1`, `ecam base=0xE0000000`, `gpa=0xE0100000`, `active=1`.
- `pci-ecam-read 0x00` returns `0x1E8210DE` (spoofed NVIDIA VID/DID from HIC profile).
- `pci-cfg 1 0 0 0 4` returns `0x2D0410DE` (real hardware), confirming ECAM shadow is distinct from CF8/CFC intercept.
- `identitytest`: PASS (CPUID, SMBIOS including `SystemFirmwareTableInformation`, PCI, EDID, MAC, disk).
- `stress smbios`: PASS.
- `smbios edge`: PASS.
- `msrtsctest 8`: PASS.
- R1 bisect suite: PASS (bitmaps `0x2`, `0x6`, `0xE`, `0x3E`, reside=300s, churn).

## Artifacts
- `HvCore_v2.sys` (signed)
- `hvctl_phaseC.exe` (signed)
