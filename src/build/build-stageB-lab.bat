@echo off
REM ==========================================================================
REM build-stageB-lab.bat — lab-safe WDK build
REM
REM Builds only a capability-reporting driver and its probe client. It does not
REM enter root mode, does not link legacy modules, and keeps the dependency
REM boundary verified by verify-lab-safe.ps1.
REM ============================================================================
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0

set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64
set LIBKM=%WDK%\Lib\%VER%\km\x64
set LIBUM="%SDKX64%\um\x64"
set LIBUCRT="%SDKX64%\ucrt\x64"

if not exist "%WDK%\Include\%VER%\km\ntddk.h" (
    echo [ERROR] WDK headers not found: %WDK%
    exit /b 1
)
if not exist "%BIN%\cl.exe" (echo [ERROR] cl.exe not found & exit /b 1)
if not exist "%BIN%\link.exe" (echo [ERROR] link.exe not found & exit /b 1)

if not exist out mkdir out
if exist out\lab_driver.obj del /q out\lab_driver.obj
if exist out\svm_probe.obj del /q out\svm_probe.obj
if exist out\hal.obj del /q out\hal.obj
if exist out\hal_descriptor.obj del /q out\hal_descriptor.obj
if exist out\ept_descriptor.obj del /q out\ept_descriptor.obj
if exist out\npt_descriptor.obj del /q out\npt_descriptor.obj
if exist out\vmcs_descriptor.obj del /q out\vmcs_descriptor.obj
if exist out\svm_descriptor.obj del /q out\svm_descriptor.obj
if exist out\lifecycle_descriptor.obj del /q out\lifecycle_descriptor.obj
if exist out\hvlabctl.obj del /q out\hvlabctl.obj
if exist out\HvCoreLab.sys del /q out\HvCoreLab.sys
if exist out\hvlabctl.exe del /q out\hvlabctl.exe

echo [1/12] compiling lab driver...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\lab_driver.obj /c ..\hvcore\lab_driver.c
if errorlevel 1 (echo [ERROR] lab driver compile failed & exit /b 1)

echo [2/12] compiling SVM capability probe...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\svm_probe.obj /c ..\hvcore\svm\probe.c
if errorlevel 1 (echo [ERROR] SVM capability probe compile failed & exit /b 1)

echo [3/12] compiling HAL core...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hal.obj /c ..\hvcore\hal.c
if errorlevel 1 (echo [ERROR] HAL core compile failed & exit /b 1)

echo [4/12] compiling HAL module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hal_descriptor.obj /c ..\hvcore\core\hal_descriptor.c
if errorlevel 1 (echo [ERROR] HAL descriptor compile failed & exit /b 1)

echo [5/12] compiling EPT module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\ept_descriptor.obj /c ..\hvcore\core\ept_descriptor.c
if errorlevel 1 (echo [ERROR] EPT descriptor compile failed & exit /b 1)

echo [6/12] compiling NPT module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\npt_descriptor.obj /c ..\hvcore\core\npt_descriptor.c
if errorlevel 1 (echo [ERROR] NPT descriptor compile failed & exit /b 1)

echo [7/12] compiling VMCS module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\vmcs_descriptor.obj /c ..\hvcore\core\vmcs_descriptor.c
if errorlevel 1 (echo [ERROR] VMCS descriptor compile failed & exit /b 1)

echo [8/12] compiling SVM module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\svm_descriptor.obj /c ..\hvcore\core\svm_descriptor.c
if errorlevel 1 (echo [ERROR] SVM descriptor compile failed & exit /b 1)

echo [9/12] compiling Lifecycle module descriptor...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 ^
  /I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" ^
  /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\lifecycle_descriptor.obj /c ..\hvcore\core\lifecycle_descriptor.c
if errorlevel 1 (echo [ERROR] Lifecycle descriptor compile failed & exit /b 1)

echo [10/12] linking HvCoreLab.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\HvCoreLab.sys out\lab_driver.obj out\svm_probe.obj out\hal.obj out\hal_descriptor.obj out\ept_descriptor.obj out\npt_descriptor.obj out\vmcs_descriptor.obj out\svm_descriptor.obj out\lifecycle_descriptor.obj ^
  /LIBPATH:%LIBKM% ntoskrnl.lib hal.lib BufferOverflowFastFailK.lib
if errorlevel 1 (echo [ERROR] lab driver link failed & exit /b 1)

echo [11/12] compiling hvlabctl.exe...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" ^
  /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc ^
  /Foout\hvlabctl.obj /c ..\client\hvlabctl.cpp
if errorlevel 1 (echo [ERROR] hvlabctl compile failed & exit /b 1)

echo [12/12] linking hvlabctl.exe...
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\hvlabctl.exe out\hvlabctl.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib
if errorlevel 1 (echo [ERROR] hvlabctl link failed & exit /b 1)

if not exist out\HvCoreLab.sys (echo [ERROR] missing HvCoreLab.sys & exit /b 1)
if not exist out\hvlabctl.exe (echo [ERROR] missing hvlabctl.exe & exit /b 1)
for %%F in (out\HvCoreLab.sys out\hvlabctl.exe) do echo [OK] %%~nxF %%~zF bytes
exit /b 0
