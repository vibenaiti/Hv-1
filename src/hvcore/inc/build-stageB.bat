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

REM Kernel-mode build: only kernel-mode SDK headers (shared + crt), NO user-mode (um/winrt/ucrt)
set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include" /I..\hvcore\inc /I..\hvcore\vmx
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
set SRC=..\hvcore\driver.c ..\hvcore\lifecycle.c ..\hvcore\hal.c ..\hvcore\smbios.c ..\hvcore\svm\svm.c ..\hvcore\svm\npt.c ..\hvcore\svm\shadow.c ..\hvcore\vmx\vmcs.c ..\hvcore\vmx\vmexit.c ..\hvcore\vmx\ept.c ..\hvcore\hv_tactical.c
"%%BIN%%\\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DSVM_B1_ACTIVE_CPU_LIMIT=%%SVM_B1_ACTIVE_CPU_LIMIT%% /DSVM_B1_PROBE_ONLY=%%SVM_B1_PROBE_ONLY%% ^
  %INC% /Fo"out\\" /c %SRC%
if errorlevel 1 ( echo [ERRO] cl hvcore & exit /b 1 )

echo [3/3] link HvCore.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\HvCore.sys out\driver.obj out\lifecycle.obj out\hal.obj out\smbios.obj out\svm.obj out\npt.obj out\shadow.obj out\vmcs.obj out\vmexit.obj out\ept.obj out\hv_tactical.obj out\hv_arch.obj out\svm_arch.obj ^
  /LIBPATH:%LIBKM% /LIBPATH:%LIBUCRT% ntoskrnl.lib hal.lib wdmsec.lib BufferOverflowFastFailK.lib
if errorlevel 1 ( echo [ERRO] link hvcore & exit /b 1 )

echo [OK] out\HvCore.sys

echo [+] hvctl.exe (user-mode)...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hvcore\inc /I..\hvcore\vmx ^
  /Foout\hvctl.obj /c ..\client\hvctl.cpp
if errorlevel 1 ( echo [ERRO] cl hvctl & exit /b 1 )
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\hvctl.exe out\hvctl.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib iphlpapi.lib
if errorlevel 1 ( echo [ERRO] link hvctl & exit /b 1 )
echo [OK] out\hvctl.exe
exit /b 0