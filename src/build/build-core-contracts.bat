@echo off
REM ==========================================================================
REM build-core-contracts.bat — compile-only VMX/SVM/EPT/NPT header gate
REM
REM This target does not execute privileged instructions and does not link or
REM load a driver. It validates the independent core contract surface before
REM any legacy module is integrated.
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
if exist out\core_contract_probe.obj del /q out\core_contract_probe.obj

echo [1/1] compiling core contract probe...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\core_contract_probe.obj /c ..\tests\core_contract_probe.c
if errorlevel 1 (echo [ERROR] core contract compile failed & exit /b 1)
if not exist out\core_contract_probe.obj (echo [ERROR] missing probe object & exit /b 1)
echo [PASS] VMX/SVM/EPT/NPT header contract
exit /b 0
