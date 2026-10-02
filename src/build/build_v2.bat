@echo off
REM ==========================================================================
REM build-v2.bat — HVCore v2.0 Build System
REM Clean, modern build with new header architecture
REM ==========================================================================
setlocal EnableDelayedExpansion
cd /d %~dp0

set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0

set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC ( echo [ERRO] MSVC nao encontrado & exit /b 1 )
set BIN=%MSVC%\bin\Hostx64\x64
echo [i] MSVC: %MSVC%

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" ^
  /I..\hvcore\inc ^
  /I..\hvcore\inc\core ^
  /I..\hvcore\inc\tactical ^
  /I..\hvcore\inc\abi ^
  /I..\hvcore\inc\hardware ^
  /I..\hvcore\inc\vmx ^
  /I..\hvcore\inc\svm ^
  /I..\hvcore\inc\sprint4 ^
  /I..\hvcore\inc\sprint5 ^
  /I..\hvcore\inc\sprint22 ^
  /I..\hvcore\inc\sprint28

set LIBUCRT="%SDKX64%\ucrt\x64"
set LIBUM="%SDKX64%\um\x64"
set LIBKM="%WDK%\Lib\%VER%\km\x64"

if not defined SVM_B1_ACTIVE_CPU_LIMIT set SVM_B1_ACTIVE_CPU_LIMIT=64
if not defined SVM_B1_PROBE_ONLY set SVM_B1_PROBE_ONLY=0

mkdir out 2>nul

echo [1/4] arch.asm (ml64)...
"%BIN%\ml64.exe" /nologo /c /Foout\hv_arch.obj ..\hvcore\hal\hv_arch.asm
if errorlevel 1 ( echo [ERRO] ml64 & exit /b 1 )

echo [2/4] Core Kernel (cl)...
set SRC=..\hvcore\driver.c ..\hvcore\lifecycle.c ..\hvcore\hal.c ..\hvcore\smbios.c ^
  ..\hvcore\svm\svm.c ..\hvcore\svm\npt.c ..\hvcore\svm\shadow.c ..\hvcore\vmx\vmcs.c ..\hvcore\vmx\vmexit.c ..\hvcore\vmx\ept.c ^
  ..\hvcore\hv_tactical.c ..\hvcore\ept_shadow.c ..\hvcore\nested_vmx.c ..\hvcore\vmm_transparency.c ^
  ..\hvcore\timing_comp.c ..\hvcore\hw_discovery.c ..\hvcore\tpm_mask.c ..\hvcore\hw_self_diagnostic.c ^
  ..\hvcore\hv_chaos_engine.c ..\hvcore\shadow_branch.c ..\hvcore\security_emulation.c ^
  ..\hvcore\hv_resilience.c ..\hvcore\hv_chaos_engine.c ..\hvcore\shadow_branch.c ^
  ..\hvcore\stealth_comm.c ..\hvcore\ghost_mode_engine.c ..\hvcore\hv_synthesis.c ^
  ..\hvcore\hv_telemetry.c ..\hvcore\hv_resilience.c ..\hvcore\hv_tactical.c ^
  ..\hvcore\hv_relocation.c ..\hvcore\hv_hotpatch.c ..\hvcore\hv_obfuscation.c ^
  ..\hvcore\hv_integrity_monitor.c ..\hvcore\hv_self_healing.c ..\hvcore\hv_forensics.c ^
  ..\hvcore\hv_profiling.c ..\hvcore\hv_hypercall.c ..\hvcore\hv_gatekeeper.c ^
  ..\hvcore\hv_etw_evasion.c ..\hvcore\hv_mission.c ..\hvcore\hic_policy_dsl.c ^
  ..\hvcore\hic_mutation_engine.c ..\hvcore\hic_persistence_kernel.c ^
  ..\hvcore\hv_ai_combat.c ..\hvcore\hv_combat.c ..\hvcore\combat_adversary_engine.c ^
  ..\hvcore\hv_instinct.c ..\hvcore\hv_instinct.c ..\hvcore\hv_policy_engine.c ^
  ..\hvcore\hv_instinct.c ..\hvcore\hv_policy_engine.c ..\hvcore\hic_policy_dsl.c ^
  ..\hvcore\hv_mission.c ..\hvcore\hic_mutation_engine.c ..\hvcore\hic_persistence_kernel.c ^
  ..\hvcore\hv_etw_evasion.c ..\hvcore\hv_peripheral_spoof.c ..\hvcore\hv_network_spoof.c ^
  ..\hvcore\hv_stealth_comm.c ..\hvcore\ghost_mode_engine.c ..\hvcore\hv_synthesis.c ^
  ..\hvcore\tpm_attestation.c ..\hvcore\sev_snp.c ..\hvcore\dma_channel.c ..\hvcore\hv_remap.c ^
  ..\hvcore\hv_remap.c ..\hvcore\sprint4\hv_spoofing_engine.c ..\hvcore\sprint5\hv_anti_detection.c ^
  ..\hvcore\sprint22\sprint22.c ..\hvcore\sprint28\hv_tactical.c

"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 ^
  /DSVM_B1_ACTIVE_CPU_LIMIT=%SVM_B1_ACTIVE_CPU_LIMIT% /DSVM_B1_PROBE_ONLY=%SVM_B1_PROBE_ONLY% ^
  %INC% /Fo"out\\" /c %SRC%
if errorlevel 1 ( echo [ERRO] cl hvcore & exit /b 1 )

echo [3/4] link HvCore.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\HvCore.sys ^
  out\driver.obj out\lifecycle.obj out\hal.obj out\smbios.obj ^
  out\svm.obj out\npt.obj out\shadow.obj out\vmcs.obj out\vmexit.obj out\ept.obj ^
  out\hv_tactical.obj out\ept_shadow.obj out\nested_vmx.obj out\vmm_transparency.obj ^
  out\timing_comp.obj out\hw_discovery.obj out\tpm_mask.obj out\hw_self_diagnostic.obj ^
  out\hv_chaos_engine.obj out\shadow_branch.obj out\security_emulation.obj ^
  out\hv_resilience.obj out\hv_chaos_engine.obj out\shadow_branch.obj ^
  out\stealth_comm.obj out\ghost_mode_engine.obj out\hv_synthesis.obj ^
  out\hv_telemetry.obj out\hv_resilience.obj out\hv_tactical.obj ^
  out\hv_relocation.obj out\hv_hotpatch.obj out\hv_obfuscation.obj ^
  out\hv_integrity_monitor.obj out\hv_self_healing.obj out\hv_forensics.obj ^
  out\hv_profiling.obj out\hv_hypercall.obj out\hv_gatekeeper.obj ^
  out\hv_etw_evasion.obj out\hv_mission.obj out\hic_policy_dsl.obj ^
  out\hic_mutation_engine.obj out\hic_persistence_kernel.obj ^
  out\hv_etw_evasion.obj out\hv_peripheral_spoof.obj out\hv_network_spoof.obj ^
  out\hv_stealth_comm.obj out\ghost_mode_engine.obj out\hv_synthesis.obj ^
  out\tpm_attestation.obj out\sev_snp.obj out\dma_channel.obj out\hv_remap.obj ^
  out\hv_remap.obj out\sprint4\hv_spoofing_engine.obj out\sprint5\hv_anti_detection.obj ^
  out\sprint22\sprint22.obj out\sprint28\hv_tactical.obj ^
  /LIBPATH:%LIBKM% /LIBPATH:%LIBUCRT% ntoskrnl.lib hal.lib wdmsec.lib BufferOverflowFastFailK.lib
if errorlevel 1 ( echo [ERRO] link hvcore & exit /b 1 )

echo [OK] out\HvCore.sys

echo [4/4] hvctl.exe (user-mode)...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc ^
  /I..\hvcore\inc\core /I..\hvcore\inc\tactical /I..\hvcore\inc\abi /I..\hvcore\inc\hardware /I..\hvcore\inc\vmx ^
  /Foout\hvctl.obj /c ..\client\hvctl.cpp
if errorlevel 1 ( echo [ERRO] cl hvctl & exit /b 1 )

"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\hvctl.exe out\hvctl.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib iphlpapi.lib
if errorlevel 1 ( echo [ERRO] link hvctl & exit /b 1 )

echo [OK] out\hvctl.exe
exit /b 0

