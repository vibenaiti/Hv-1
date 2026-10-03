@echo off
REM ==========================================================================
REM build-hiccomm.bat — compila HicCommunicationDriver (KMDF) com WDK NuGet
REM Pre-req: mesma toolchain do Stage B (C:\hv\wdk + VS Build Tools).
REM Uso: build-hiccomm.bat   (rodar em C:\hv\src\build)
REM ==========================================================================
setlocal EnableDelayedExpansion
cd /d %~dp0

set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set WDFVER=1.35

set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC ( echo [ERRO] MSVC nao encontrado & exit /b 1 )
set BIN=%MSVC%\bin\Hostx64\x64
echo [i] MSVC: %MSVC%

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%WDK%\Include\wdf\kmdf\%WDFVER%" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I..\hiccomm
set LIBUCRT="%SDKX64%\ucrt\x64"
set LIBUM="%SDKX64%\um\x64"
set LIBKM="%WDK%\Lib\%VER%\km\x64"
set LIBWDF="%WDK%\Lib\wdf\kmdf\x64\%WDFVER%"

mkdir out 2>nul

echo [1/3] Hic hypercall bridge (ml64)...
"%BIN%\ml64.exe" /nologo /c /Foout\hic_hypercall.obj ..\hiccomm\hic_hypercall.asm
if errorlevel 1 ( echo [ERRO] ml64 hic hypercall & exit /b 1 )

echo [2/3] HicCommunicationDriver (cl)...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /wd4324 /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 ^
  %INC% /Fo"out\\" /c ..\hiccomm\hic_comm.c
if errorlevel 1 ( echo [ERRO] cl hiccomm & exit /b 1 )

echo [3/3] link hic_comm.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\hic_comm.sys out\hic_comm.obj out\hic_hypercall.obj ^
  /LIBPATH:%LIBKM% /LIBPATH:%LIBUCRT% /LIBPATH:%LIBWDF% ^
  ntoskrnl.lib WdfDriverEntry.lib WdfLdr.lib BufferOverflowFastFailK.lib
if errorlevel 1 ( echo [ERRO] link hiccomm & exit /b 1 )

echo [OK] out\hic_comm.sys

REM Copy INF
copy /Y ..\hiccomm\hic_comm.inf out\hic_comm.inf >nul
echo [OK] out\hic_comm.inf

exit /b 0
