@echo off
REM ==========================================================================
REM build-phaseC-spoof.bat — Phase C + hardware-identity spoofing modules
REM Adds SMBIOS/PCI/identity support on top of the SafeLab SVM backend.
REM Target: HvCore_v2.sys + hvctl_phaseC.exe
REM
REM Override defaults via environment variables:
REM   WDK_ROOT          (default: C:\hv\wdk)
REM   MSVC_ROOT         (default: C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC)
REM ==========================================================================
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0

if not defined WDK_ROOT set WDK_ROOT=C:\hv\wdk
if not defined MSVC_ROOT set MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
REM NESTED_PROBE (v0.33 Fase 5 etapa 1): sonda de observacao do init do vgk
REM (shadow VM_CR/VM_HSAVE_PA sem tocar hardware, dump do VMCB12 no VMRUN,
REM intercepts temporarios VMLOAD/VMSAVE/STGI/CLGI/SKINIT, ring ->
REM C:\hvstack_v2\logs\svm-probe.log). Default DESLIGADO (ver nota Fase 6.5).
REM Para compilar COM a sonda (diagnostico puntual): set NESTED_PROBE=1
REM Fase 6.5 (2026-10-22): default VIRADO para 0 — bissecao em bancada provou
REM que a sonda e' a fonte dos freezes mudos/0xA KiTimerWaitTest:
REM SvmProbeRecord roda no fast dispatch (root mode, GIF=0, stack de vmexit) e
REM chama IoQueueWorkItem ao atingir o flush threshold -> corrupcao das filas
REM de trabalho/timer do kernel (freeze sem dump; PML4 do System corrompida).
REM Evidencia: CPUID_ON+probe = freeze ~40s; CPUID_ON+NESTED_PROBE=0 = 12min
REM limpo com 160423 exits; MINIMAL/TSC_ONLY (probe on, ~22 exits) limpos —
REM o ring so atinge o threshold sob exits frequentes (CPUID).
REM NAO re-ligar sem antes mover o flush para contexto PASSIVE (flag + timer).
if not defined NESTED_PROBE set NESTED_PROBE=0
REM BISECT (Fase 6.5): gates de bissecao do resident. Default = comportamento
REM atual. Armar via env var =1 antes de chamar o batch, ex:
REM   set HV_BISECT_NO_TSC_MSR=1 && build-phaseC-spoof.bat
REM   HV_BISECT_NO_CPUID       guest ve CPUID nativo (sem intercept)
REM   HV_BISECT_NO_TSC_MSR     TSC/APIC_BASE nativos (EFER segue interceptado)
REM   HV_BISECT_NO_PROBE_INSTR sem intercept VMLOAD/VMSAVE/STGI/CLGI/SKINIT
REM   HV_BISECT_NO_NPT_EXTRAS  NPT 1:1 puro (sem NPT shadow per-vCPU)
REM   HV_BISECT_TSC_ZERO       TscOffset=0 fixo, WRMSR TSC nativo (sem
REM                            write-intercept), RDMSR TSC = host+0
REM   HV_GAME_NOSHADOW         (Adendo 8/T2) nenhuma NPT shadow registrada —
REM                            NPT 1:1 puro (SMBIOS/PCI-ECAM/per-vCPU off)
REM   HV_BISECT_NO_WATCHDOG    (Adendo 8/H4) sem watchdog thread do canal
REM                            (sem self-heal, sem drain do sniffer)
for %%V in (HV_BISECT_NO_CPUID HV_BISECT_NO_TSC_MSR HV_BISECT_NO_PROBE_INSTR HV_BISECT_NO_NPT_EXTRAS HV_BISECT_TSC_ZERO HV_GAME_NOSHADOW HV_BISECT_NO_WATCHDOG) do (
    if "!%%V!"=="1" set BISECT_FLAGS=!BISECT_FLAGS! /D%%V=1
)
REM HV_NPT_HIDE_VMM: default OFF desde 2026-10-24 (Adendo 9) — esconder as
REM tabelas NPT minava paginas de RAM do guest (not-present em GPA usavel):
REM sob pressao de memoria o Windows tocava a pagina minada = #NPF = HVR1
REM (causa raiz de TODOS os freezes resident+carga, confirmado A/B no churn:
REM hide=1 morre em 2-8min; hide=0 16min limpos / 22,8TB). Stealth das
REM tabelas fica como divida (ver Adendo 9). Ligar so p/ diagnostico: =1.
if not "%HV_NPT_HIDE_VMM%"=="1" set BISECT_FLAGS=!BISECT_FLAGS! /DHV_NPT_HIDE_VMM=0
if not defined BISECT_FLAGS set BISECT_FLAGS=
set VER=10.0.28000.0

set WDK=%WDK_ROOT%\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c

for /d %%i in ("%MSVC_ROOT%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64
set LIBKM=%WDK%\Lib\%VER%\km\x64
set LIBUM="%SDKX64%\um\x64"
set LIBUCRT="%SDKX64%\ucrt\x64"

if not exist "%WDK%\Include\%VER%\km\ntddk.h" (echo [ERROR] WDK headers not found & exit /b 1)
if not exist "%BIN%\cl.exe" (echo [ERROR] cl.exe not found & exit /b 1)
if not exist "%BIN%\link.exe" (echo [ERROR] link.exe not found & exit /b 1)
if not exist "%BIN%\ml64.exe" (echo [ERROR] ml64.exe not found & exit /b 1)

if not exist out mkdir out

REM Clean previous
for %%F in (driver lifecycle_phaseC hal_phaseC svm npt svm_contract
            hal_descriptor ept_descriptor npt_descriptor
            vmcs_descriptor svm_descriptor lifecycle_descriptor
            hardware_identity smbios npt_shadow
            mo_vanguard mo_ac_killer mo_cheat_engine mo_secure_channel mo_pe_tools
            hvlabctl HvCore) do (
    if exist out\%%F.obj del /q out\%%F.obj 2>nul
)
if not exist out\HvCore_v2.sys del /q out\HvCore_v2.sys
if not exist out\HvCore.pdb del /q out\HvCore.pdb
if not exist out\HvCore.map del /q out\HvCore.map
if not exist out\hvctl_phaseC.exe del /q out\hvctl_phaseC.exe

echo [1/3] assembling svm_arch.asm...
"%BIN%\ml64.exe" /nologo /c /Foout\svm_arch.obj ..\hvcore\svm\svm_arch.asm
if errorlevel 1 (echo [ERROR] ml64 svm_arch & exit /b 1)

REM Compile kernel sources
set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc /I..\hvcore\inc\sprint4 /I..\hvcore\svm /I..\products\mo_vanguard\inc /I..\products\mo_vanguard\kernel
set FLAGS=/nologo /kernel /GS- /W4 /WX /wd4005 /wd4142 /wd4189 /wd4100 /wd4146 /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DHARDWARE_IDENTITY_ENABLE=1 /DSMBIOS_SPOOF_ENABLE=1 /DNPT_SHADOW_ENABLE=1 /DPCI_SPOOF_ENABLE=1 /DMO_VANGUARD_ENABLE=1
if "%NESTED_PROBE%"=="1" set FLAGS=%FLAGS% /DNESTED_PROBE_ENABLE=1
if defined BISECT_FLAGS set FLAGS=%FLAGS%%BISECT_FLAGS%
echo [build] NESTED_PROBE=%NESTED_PROBE% BISECT=[%BISECT_FLAGS%]

echo [2/6] compiling driver + HAL + lifecycle_phaseC...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\driver.obj /c ..\hvcore\driver_phaseC.c
if errorlevel 1 (echo [ERROR] driver_phaseC.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\hal.obj /c ..\hvcore\hal_phaseC.c
if errorlevel 1 (echo [ERROR] hal_phaseC.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\lifecycle_phaseC.obj /c ..\hvcore\lifecycle_phaseC.c
if errorlevel 1 (echo [ERROR] lifecycle_phaseC.c & exit /b 1)

echo [3/6] compiling SVM backend...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\svm.obj /c ..\hvcore\svm_phaseC.c
if errorlevel 1 (echo [ERROR] svm_phaseC.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\npt.obj /c ..\hvcore\svm\npt.c
if errorlevel 1 (echo [ERROR] svm/npt.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\svm_contract.obj /c ..\hvcore\svm\contract.c
if errorlevel 1 (echo [ERROR] svm/contract.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\npt_shadow.obj /c ..\hvcore\svm\npt_shadow.c
if errorlevel 1 (echo [ERROR] svm/npt_shadow.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\pci_spoof.obj /c ..\hvcore\svm\pci_spoof.c
if errorlevel 1 (echo [ERROR] svm/pci_spoof.c & exit /b 1)

echo [3b/6] compiling M+O Vanguard modules (v0.32 re-enable, dynamic offsets)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\mo_vanguard.obj /c ..\products\mo_vanguard\kernel\mo_vanguard.c
if errorlevel 1 (echo [ERROR] products/mo_vanguard/kernel/mo_vanguard.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\mo_ac_killer.obj /c ..\products\mo_vanguard\kernel\mo_ac_killer.c
if errorlevel 1 (echo [ERROR] products/mo_vanguard/kernel/mo_ac_killer.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\mo_cheat_engine.obj /c ..\products\mo_vanguard\kernel\mo_cheat_engine.c
if errorlevel 1 (echo [ERROR] products/mo_vanguard/kernel/mo_cheat_engine.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\mo_secure_channel.obj /c ..\products\mo_vanguard\kernel\mo_secure_channel.c
if errorlevel 1 (echo [ERROR] products/mo_vanguard/kernel/mo_secure_channel.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\mo_pe_tools.obj /c ..\products\mo_vanguard\kernel\mo_pe_tools.c
if errorlevel 1 (echo [ERROR] products/mo_vanguard/kernel/mo_pe_tools.c & exit /b 1)

echo [4/6] compiling SafeLab descriptors...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\hal_descriptor.obj /c ..\hvcore\core\hal_descriptor.c
if errorlevel 1 (echo [ERROR] hal_descriptor.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\ept_descriptor.obj /c ..\hvcore\core\ept_descriptor.c
if errorlevel 1 (echo [ERROR] ept_descriptor.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\npt_descriptor.obj /c ..\hvcore\core\npt_descriptor.c
if errorlevel 1 (echo [ERROR] npt_descriptor.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\vmcs_descriptor.obj /c ..\hvcore\core\vmcs_descriptor.c
if errorlevel 1 (echo [ERROR] vmcs_descriptor.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\svm_descriptor.obj /c ..\hvcore\core\svm_descriptor.c
if errorlevel 1 (echo [ERROR] svm_descriptor.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\lifecycle_descriptor.obj /c ..\hvcore\core\lifecycle_descriptor.c
if errorlevel 1 (echo [ERROR] lifecycle_descriptor.c & exit /b 1)

echo [5/6] compiling hardware identity + SMBIOS modules...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\hardware_identity.obj /c ..\hvcore\hardware_identity.c
if errorlevel 1 (echo [ERROR] hardware_identity.c & exit /b 1)
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\smbios.obj /c ..\hvcore\smbios.c
if errorlevel 1 (echo [ERROR] smbios.c & exit /b 1)
echo [6/6] linking HvCore_v2.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /debug /pdb:out\HvCore.pdb /map:out\HvCore.map /mapinfo:exports ^
  /out:out\HvCore_v2.sys ^
  out\driver.obj out\hal.obj out\lifecycle_phaseC.obj out\svm.obj out\npt.obj out\svm_contract.obj ^
  out\npt_shadow.obj out\pci_spoof.obj out\hardware_identity.obj out\smbios.obj ^
  out\mo_vanguard.obj out\mo_ac_killer.obj out\mo_cheat_engine.obj ^
  out\mo_secure_channel.obj out\mo_pe_tools.obj ^
  out\svm_arch.obj ^
  out\hal_descriptor.obj out\ept_descriptor.obj out\npt_descriptor.obj ^
  out\vmcs_descriptor.obj out\svm_descriptor.obj out\lifecycle_descriptor.obj ^
  /LIBPATH:%LIBKM% ntoskrnl.lib hal.lib BufferOverflowFastFailK.lib aux_klib.lib
if errorlevel 1 (echo [ERROR] link HvCore_v2.sys & exit /b 1)

echo [7/8] compiling hvctl_phaseC.exe...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\macspoof ^
  /Foout\hvctl.obj /c ..\client\hvctl_phaseC.c
if errorlevel 1 (echo [ERROR] hvctl_phaseC.c & exit /b 1)
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\hvctl_phaseC.exe out\hvctl.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib iphlpapi.lib
if errorlevel 1 (echo [ERROR] link hvctl_phaseC.exe & exit /b 1)

echo [8/8] compiling mo_cli.exe...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\products\mo_vanguard\inc ^
  /Foout\mo_cli.obj /c ..\products\mo_vanguard\client\mo_cli.c
if errorlevel 1 (echo [ERROR] mo_cli.c & exit /b 1)
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\mo_cli.exe out\mo_cli.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib
if errorlevel 1 (echo [ERROR] link mo_cli.exe & exit /b 1)

if not exist out\HvCore_v2.sys (echo [ERROR] missing HvCore_v2.sys & exit /b 1)
if not exist out\HvCore.pdb (echo [ERROR] missing HvCore.pdb & exit /b 1)
if not exist out\HvCore.map (echo [ERROR] missing HvCore.map & exit /b 1)
if not exist out\hvctl_phaseC.exe (echo [ERROR] missing hvctl_phaseC.exe & exit /b 1)
if not exist out\mo_cli.exe (echo [ERROR] missing mo_cli.exe & exit /b 1)

for %%F in (out\HvCore_v2.sys out\HvCore.pdb out\HvCore.map out\hvctl_phaseC.exe out\mo_cli.exe) do echo [OK] %%~nxF %%~zF bytes
exit /b 0
