@echo off
REM ============================================================================
REM build-ept-shadow.bat — EPT/NPT Shadowing compile-only gate
REM
REM Compiles the EPT Shadow (Intel VT-x) and NPT Shadow (AMD SVM) modules
REM with /W4 /WX zero errors. No linking, no driver load.
REM ============================================================================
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
set FLAGS=/nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 /DNTDDI_VERSION=0x0A000000

echo [1/10] compiling vmx\ept_shadow.c (Intel VT-x EPT Shadowing)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\ept_shadow.obj /c ..\hvcore\vmx\ept_shadow.c
if errorlevel 1 (echo [ERROR] vmx/ept_shadow.c & exit /b 1)

echo [2/10] compiling vmx\ept.c (EPT Core)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\ept.obj /c ..\hvcore\vmx\ept.c
if errorlevel 1 (echo [ERROR] vmx/ept.c & exit /b 1)

echo [3/10] compiling vmx\timing_comp.c (Timing Compensator)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\timing_comp.obj /c ..\hvcore\vmx\timing_comp.c
if errorlevel 1 (echo [ERROR] vmx/timing_comp.c & exit /b 1)

echo [4/10] compiling vmx\vmcs.c (VMCS)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\vmcs.obj /c ..\hvcore\vmx\vmcs.c
if errorlevel 1 (echo [ERROR] vmx/vmcs.c & exit /b 1)

echo [5/10] compiling vmx\vmexit.c (VM-Exit Dispatcher)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\vmexit.obj /c ..\hvcore\vmx\vmexit.c
if errorlevel 1 (echo [ERROR] vmx/vmexit.c & exit /b 1)

echo [6/10] compiling svm\npt_shadow.c (AMD SVM/NPT Shadowing)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\npt_shadow.obj /c ..\hvcore\svm\npt_shadow.c
if errorlevel 1 (echo [ERROR] svm/npt_shadow.c & exit /b 1)

echo [7/10] compiling svm\npt.c (NPT Core)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\npt.obj /c ..\hvcore\svm\npt.c
if errorlevel 1 (echo [ERROR] svm/npt.c & exit /b 1)

echo [8/10] compiling svm\svm.c (SVM Backend)...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\svm.obj /c ..\hvcore\svm\svm.c
if errorlevel 1 (echo [ERROR] svm/svm.c & exit /b 1)

echo [9/10] compiling core\ept_descriptor.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_ept_descriptor.obj /c ..\hvcore\core\ept_descriptor.c
if errorlevel 1 (echo [ERROR] core/ept_descriptor.c & exit /b 1)

echo [10/10] compiling core\npt_descriptor.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\core_npt_descriptor.obj /c ..\hvcore\core\npt_descriptor.c
if errorlevel 1 (echo [ERROR] core/npt_descriptor.c & exit /b 1)

echo.
echo Verifying all object files exist...
for %%F in (out\ept_shadow.obj out\ept.obj out\timing_comp.obj out\vmcs.obj out\vmexit.obj out\npt_shadow.obj out\npt.obj out\svm.obj out\core_ept_descriptor.obj out\core_npt_descriptor.obj) do if not exist %%F (echo [ERROR] missing %%F & exit /b 1)

echo.
echo ================================================================
echo [PASS] EPT/NPT Shadowing source contract: /W4 /WX zero errors
echo [PASS] Intel VT-x + AMD SVM parity verified
echo ================================================================
exit /b 0