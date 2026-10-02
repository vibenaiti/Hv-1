@echo off
REM ==========================================================================
REM build-core-sources.bat — compile-only safe core source gate
REM
REM Compiles the safe HAL/EPT/NPT implementations plus the VMX contract,
REM SVM contract, and read-only SVM capability probe. It never links or loads
REM a driver. The legacy svm.c launch path remains excluded until its
REM dependencies are decomposed.
REM ==========================================================================
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0

set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64

if not exist "%WDK%\Include\%VER%\km\ntddk.h" (echo [ERROR] WDK headers not found & exit /b 1)
if not exist "%BIN%\cl.exe" (echo [ERROR] cl.exe not found & exit /b 1)
if not exist out mkdir out

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc
set FLAGS=/nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1

for %%F in (out\core_hal.obj out\core_ept.obj out\core_npt.obj out\core_vmcs.obj out\core_contract.obj out\core_probe.obj out\core_runtime_contract.obj out\core_vmx_runtime_contract.obj out\core_ept_runtime_contract.obj out\core_npt_runtime_contract.obj out\core_lifecycle_runtime_contract.obj out\core_module_contract.obj out\core_legacy_placeholder.obj out\core_hal_runtime_contract.obj) do if exist out\core_%%~nF.obj del /q out\core_%%~nF.obj

echo [1/14] compiling hal.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_hal.obj /c ..\hvcore\hal.c
if errorlevel 1 (echo [ERROR] hal.c & exit /b 1)

echo [2/14] compiling vmx\ept.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_ept.obj /c ..\hvcore\vmx\ept.c
if errorlevel 1 (echo [ERROR] vmx/ept.c & exit /b 1)

echo [3/14] compiling svm\npt.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_npt.obj /c ..\hvcore\svm\npt.c
if errorlevel 1 (echo [ERROR] svm/npt.c & exit /b 1)

echo [4/14] compiling vmx\vmcs.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_vmcs.obj /c ..\hvcore\vmx\vmcs.c
if errorlevel 1 (echo [ERROR] vmx/vmcs.c & exit /b 1)

echo [5/14] compiling svm\contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_contract.obj /c ..\hvcore\svm\contract.c
if errorlevel 1 (echo [ERROR] svm/contract.c & exit /b 1)

echo [6/14] compiling svm\probe.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_probe.obj /c ..\hvcore\svm\probe.c
if errorlevel 1 (echo [ERROR] svm/probe.c & exit /b 1)

echo [7/14] compiling svm\runtime_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_runtime_contract.obj /c ..\hvcore\svm\runtime_contract.c
if errorlevel 1 (echo [ERROR] svm/runtime_contract.c & exit /b 1)

echo [8/14] compiling vmx\runtime_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_vmx_runtime_contract.obj /c ..\hvcore\vmx\runtime_contract.c
if errorlevel 1 (echo [ERROR] vmx/runtime_contract.c & exit /b 1)

echo [9/14] compiling vmx\ept_runtime_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_ept_runtime_contract.obj /c ..\hvcore\vmx\ept_runtime_contract.c
if errorlevel 1 (echo [ERROR] vmx/ept_runtime_contract.c & exit /b 1)

echo [10/14] compiling svm\npt_runtime_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_npt_runtime_contract.obj /c ..\hvcore\svm\npt_runtime_contract.c
if errorlevel 1 (echo [ERROR] svm/npt_runtime_contract.c & exit /b 1)

echo [11/14] compiling lifecycle\runtime_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_lifecycle_runtime_contract.obj /c ..\hvcore\lifecycle\runtime_contract.c
if errorlevel 1 (echo [ERROR] lifecycle/runtime_contract.c & exit /b 1)

echo [12/14] compiling core\module_contract.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_module_contract.obj /c ..\hvcore\core\module_contract.c
if errorlevel 1 (echo [ERROR] core/module_contract.c & exit /b 1)

echo [13/14] compiling core\legacy_placeholder.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_legacy_placeholder.obj /c ..\hvcore\core\legacy_placeholder.c
if errorlevel 1 (echo [ERROR] core/legacy_placeholder.c & exit /b 1)

echo [14/14] compiling hal\runtime_contract.c...
"\%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_hal_runtime_contract.obj /c ..\hvcore\hal\runtime_contract.c
if errorlevel 1 (echo [ERROR] hal/runtime_contract.c & exit /b 1)

echo [15/15] compiling lifecycle_phaseC.c...
"\%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_lifecycle_phaseC.obj /c ..\hvcore\lifecycle_phaseC.c
if errorlevel 1 (echo [ERROR] lifecycle_phaseC.c & exit /b 1)

for %%F in (out\core_hal.obj out\core_ept.obj out\core_npt.obj out\core_vmcs.obj out\core_contract.obj out\core_probe.obj out\core_runtime_contract.obj out\core_vmx_runtime_contract.obj out\core_ept_runtime_contract.obj out\core_npt_runtime_contract.obj out\core_lifecycle_runtime_contract.obj out\core_module_contract.obj out\core_legacy_placeholder.obj out\core_hal_runtime_contract.obj out\core_lifecycle_phaseC.obj) do if not exist %%F (echo [ERROR] missing %%F & exit /b 1)
echo [PASS] HAL/VMX/SVM/EPT/NPT source contract
exit /b 0
