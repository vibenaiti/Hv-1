# EfiGuard Bootkit Integration

Boot-time UEFI integration for loading unsigned HvCore drivers without Microsoft signing and without permanent `testsigning`.

## What this does

- Installs the EfiGuard UEFI loader as a firmware boot entry.
- Boots Windows with DSE (Driver Signature Enforcement) patchable at runtime.
- `EfiDSEFix.exe -d` disables DSE after logon so `HvCore_v2.sys` can be started via SCM without a valid MS signature and with `testsigning off`.

## Prerequisites

- Secure Boot must be **disabled** in firmware.
- Windows target is UEFI (GPT + ESP).
- Run all PowerShell scripts as Administrator.

## Files

```
bin/EfiGuard-v1.4/EFI/Boot/Loader.efi        # EfiGuard chain-loader
bin/EfiGuard-v1.4/EFI/Boot/EfiGuardDxe.efi   # EfiGuard DXE driver
bin/EfiGuard-v1.4/EfiDSEFix.exe              # Runtime DSE disabler
scripts/install-efiguard.ps1                 # Copy loader to ESP and create BCD entry
scripts/setup-autostart.ps1                  # Schedule EfiDSEFix -d on every logon
scripts/install-hvcore.ps1                   # Install/start HvCore_v2.sys
scripts/uninstall-hvcore.ps1                 # Stop/remove HvCore_v2.sys
```

## One-time install

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\install-efiguard.ps1
powershell -ExecutionPolicy Bypass -File .\scripts\setup-autostart.ps1
```

After the next reboot Windows boots via EfiGuard.

## Per-boot workflow

1. EfiGuard loader runs and boots Windows normally.
2. At logon, the scheduled task runs `EfiDSEFix.exe -d`.
3. Now any unsigned driver can be loaded:
   ```powershell
   .\scripts\install-hvcore.ps1
   ```
4. Launch hypervisor:
   ```
   hvctl_phaseC.exe launch resident
   ```

## Rollback

Boot the normal Windows Boot Manager entry from firmware boot menu, or run:
```cmd
bcdedit /set {fwbootmgr} displayorder {bootmgr} /addfirst
```

## License / Origin

EfiGuard v1.4 binaries are from Mattiwatti/EfiGuard (GPL-3.0). They are redistributed here unmodified for integration convenience. Source is available at https://github.com/Mattiwatti/EfiGuard.
