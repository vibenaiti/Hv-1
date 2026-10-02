@echo off
REM ==========================================================================
REM build-stageB.bat -- compila HvCore.sys (driver + asm) com WDK NuGet
REM Pre-req: mesma toolchain do Stage A (C:\hv\wdk + VS Build Tools).
REM Uso: build-stageB.bat   (rodar em C:\hv\src\build)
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

REM Kernel target: do not add um/winrt/ucrt include roots here.
REM User-mode targets below receive their SDK include roots explicitly.
set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc /I..\hvcore\inc\core /I..\hvcore\inc\tactical /I..\hvcore\inc\abi /I..\hvcore\inc\hardware /I..\hvcore\inc\svm /I..\hvcore\inc\sprint3 /I..\hvcore\inc\sprint4 /I..\hvcore\inc\sprint5 /I..\hvcore\inc\sprint22 /I..\hvcore\inc\sprint28 /I..\hvcore\vmx /I..\hvcore\vmx\sprint5
set LIBUCRT="%SDKX64%\ucrt\x64"
set LIBUM="%SDKX64%\um\x64"
set LIBKM="%WDK%\Lib\%VER%\km\x64"
if not defined SVM_B1_ACTIVE_CPU_LIMIT set SVM_B1_ACTIVE_CPU_LIMIT=64
if not defined SVM_B1_PROBE_ONLY set SVM_B1_PROBE_ONLY=0

mkdir out 2>nul

echo [1/3] arch.asm (ml64)...
"%BIN%\ml64.exe" /nologo /c /Foout\hv_arch.obj ..\hvcore\vmx\vmx_arch.asm
if errorlevel 1 ( echo [ERRO] ml64 & exit /b 1 )
"%BIN%\ml64.exe" /nologo /c /Foout\svm_arch.obj ..\hvcore\svm\svm_arch.asm
if errorlevel 1 ( echo [ERRO] ml64 svm & exit /b 1 )

echo [2/3] HvCore (cl)...
set SRC=..\hvcore\driver.c ..\hvcore\lifecycle.c ..\hvcore\hal.c ..\hvcore\smbios.c ..\hvcore\svm\svm.c ..\hvcore\svm\npt.c ..\hvcore\svm\shadow.c ..\hvcore\vmx\vmcs.c ..\hvcore\vmx\vmexit.c ..\hvcore\vmx\ept.c ..\hvcore\ghost_mode_engine.c ..\hvcore\stealth_comm.c ..\hvcore\combat_adversary_engine.c ..\hvcore\vmx\vmm_transparency.c ..\hvcore\vmx\ept_shadow.c ..\hvcore\vmx\timing_comp.c ..\hvcore\vmx\nested_vmx.c ..\hvcore\vmx\tpm_mask.c ..\hvcore\vmx\hw_self_diagnostic.c ..\hvcore\vmx\hv_stress_test.c ..\hvcore\vmx\hv_resilience.c ..\hvcore\vmx\security_emulation.c ..\hvcore\vmx\shadow_branch.c ..\hvcore\vmx\hv_chaos_engine.c ..\hvcore\vmx\hw_discovery.c ..\hvcore\hardware_identity.c ..\hvcore\vmx\hv_interceptor.c ..\hvcore\vmx\hv_peripheral_spoof.c ..\hvcore\vmx\hv_network_spoof.c ..\hvcore\vmx\hv_hypercall.c ..\hvcore\hv_gatekeeper.c ..\hvcore\hv_validation.c ..\hvcore\hv_mission.c ..\hvcore\hv_telemetry.c ..\hvcore\hv_spoofing_payloads.c ..\hvcore\hic_policy_dsl.c ..\hvcore\hic_profile_db.c ..\hvcore\hv_integrity_monitor.c ..\hvcore\hic_persistence_kernel.c ..\hvcore\hv_etw_evasion.c ..\hvcore\hic_mutation_engine.c ..\hvcore\hv_obfuscation.c ..\hvcore\hv_polymorphic.c ..\hvcore\hv_relocation.c ..\hvcore\hv_hotpatch.c ..\hvcore\hv_timing_switch.c ..\hvcore\hv_sidechannel.c ..\hvcore\hv_combat.c ..\hvcore\hv_forensics.c ..\hvcore\hv_ai_combat.c ..\hvcore\hv_uefi.c ..\hvcore\hv_stealth_comm.c ..\hvcore\hv_self_healing.c ..\hvcore\hv_instinct.c ..\hvcore\hv_policy_engine.c ..\hvcore\hv_profiling.c ..\hvcore\hv_remap.c ..\hvcore\hv_synthesis.c ..\hvcore\hv_tactical.c ..\hvcore\sev_snp.c ..\hvcore\tpm_attestation.c ..\hvcore\dma_channel.c ..\hvcore\sprint22.c ..\hvcore\vmx\sprint3\hv_sprint3_stress.c ..\hvcore\vmx\sprint4\hv_spoofing_engine.c ..\hvcore\vmx\sprint5\hv_anti_detection.c
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DSVM_B1_ACTIVE_CPU_LIMIT=%SVM_B1_ACTIVE_CPU_LIMIT% /DSVM_B1_PROBE_ONLY=%SVM_B1_PROBE_ONLY% ^
  %INC% /Fo"out\\" /c %SRC%
if errorlevel 1 ( echo [ERRO] cl hvcore & exit /b 1 )

echo [3/3] link HvCore.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\HvCore.sys out\driver.obj out\lifecycle.obj out\hal.obj out\smbios.obj out\svm.obj out\npt.obj out\shadow.obj out\vmcs.obj out\vmexit.obj out\ept.obj out\hv_arch.obj out\svm_arch.obj out\ghost_mode_engine.obj out\stealth_comm.obj out\combat_adversary_engine.obj out\vmm_transparency.obj out\ept_shadow.obj out\timing_comp.obj out\nested_vmx.obj out\tpm_mask.obj out\hw_self_diagnostic.obj out\hv_stress_test.obj out\hv_resilience.obj out\security_emulation.obj out\shadow_branch.obj out\hv_chaos_engine.obj out\hv_sprint3_stress.obj out\hv_spoofing_engine.obj out\hv_anti_detection.obj out\hw_discovery.obj out\hardware_identity.obj out\hv_interceptor.obj out\hv_peripheral_spoof.obj out\hv_network_spoof.obj out\hv_hypercall.obj out\hv_gatekeeper.obj out\hv_validation.obj out\hv_mission.obj out\hv_telemetry.obj out\hv_spoofing_payloads.obj out\hic_policy_dsl.obj out\hic_profile_db.obj out\hv_integrity_monitor.obj out\hic_persistence_kernel.obj out\hv_etw_evasion.obj out\hic_mutation_engine.obj out\hv_obfuscation.obj out\hv_polymorphic.obj out\hv_relocation.obj out\hv_hotpatch.obj out\hv_timing_switch.obj out\hv_sidechannel.obj out\hv_combat.obj out\hv_forensics.obj out\hv_ai_combat.obj out\hv_uefi.obj out\hv_stealth_comm.obj out\hv_self_healing.obj out\hv_instinct.obj out\hv_policy_engine.obj out\hv_profiling.obj out\hv_remap.obj out\hv_synthesis.obj out\hv_tactical.obj out\sev_snp.obj out\tpm_attestation.obj out\dma_channel.obj out\sprint22.obj ^
  /LIBPATH:%LIBKM% /LIBPATH:%LIBUCRT% ntoskrnl.lib hal.lib wdmsec.lib BufferOverflowFastFailK.lib bcrypt.lib
if errorlevel 1 ( echo [ERRO] link hvcore & exit /b 1 )

echo [OK] out\HvCore.sys

echo [4/4] Verificação de hot path (No-SSE/AVX)...
python verify-hotpath.py out\timing_comp.obj out\vmexit.obj out\vmcs.obj out\vmm_transparency.obj out\hv_arch.obj
if errorlevel 1 ( echo [ERRO] verificação de hot path falhou & exit /b 1 )
echo [OK] hot path livre de SSE/AVX

echo [+] HicClient.dll (user-mode SDK)...
set HIC_SRC=..\hvcore\hic_client.cpp
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /DHICCLIENT_EXPORTS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hic_client.obj /c %HIC_SRC%
if errorlevel 1 ( echo [ERRO] cl HicClient & exit /b 1 )
"%BIN%\link.exe" /nologo /dll /machine:x64 /incremental:no ^
  /out:out\HicClient.dll out\hic_client.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib bcrypt.lib crypt32.lib ^
  /IMPLIB:out\HicClient.lib
if errorlevel 1 ( echo [ERRO] link HicClient & exit /b 1 )
echo [OK] out\HicClient.dll

echo [+] HicLoader.dll (Loader Framework)....
set LOADER_SRC=..\client\hic_loader.cpp
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /DHICLOADER_EXPORTS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hic_loader.obj /c %LOADER_SRC%
if errorlevel 1 ( echo [ERRO] cl HicLoader & exit /b 1 )
"%BIN%\link.exe" /nologo /dll /machine:x64 /incremental:no ^
  /out:out\HicLoader.dll out\hic_loader.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib bcrypt.lib crypt32.lib iphlpapi.lib wmiutils.lib ^
  /IMPLIB:out\HicLoader.lib
if errorlevel 1 ( echo [ERRO] link HicLoader & exit /b 1 )
echo [OK] out\HicLoader.dll

echo [+] hvctl.exe (legacy user-mode control)...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hvctl.obj /c ..\client\hvctl.cpp
if errorlevel 1 ( echo [ERRO] cl hvctl & exit /b 1 )
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\hvctl.exe out\hvctl.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib iphlpapi.lib
if errorlevel 1 ( echo [ERRO] link hvctl & exit /b 1 )
echo [OK] out\hvctl.exe

exit /b 0
