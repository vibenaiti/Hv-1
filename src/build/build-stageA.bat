@echo off
REM ==========================================================================
REM Uso: build-stageA.bat   (rodar em C:\hv\src\build)
REM ==========================================================================
setlocal EnableDelayedExpansion
cd /d %~dp0

set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0

REM --- localizar MSVC ---
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC ( echo [ERRO] MSVC nao encontrado & exit /b 1 )
set BIN=%MSVC%\bin\Hostx64\x64
echo [i] MSVC: %MSVC%

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include"
set LIBUCRT="%SDKX64%\ucrt\x64"
set LIBUM="%SDKX64%\um\x64"
set LIBKM="%WDK%\Lib\%VER%\km\x64"

mkdir out 2>nul

echo [1/2] DiskSpoof.sys (kernel)...
"%BIN%\cl.exe" /nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 ^
  %INC% /Foout\diskspoof.obj /c ..\diskspoof\diskspoof.c
if errorlevel 1 ( echo [ERRO] cl driver & exit /b 1 )

"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /out:out\DiskSpoof.sys out\diskspoof.obj ^
  /LIBPATH:%LIBKM% /LIBPATH:%LIBUCRT% ntoskrnl.lib hal.lib wdmsec.lib BufferOverflowFastFailK.lib
if errorlevel 1 ( echo [ERRO] link driver & exit /b 1 )

echo [2/2] fpcheck.exe (usermode)...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" ^
  /Foout\fpcheck.obj /c ..\client\fpcheck.cpp
if errorlevel 1 ( echo [ERRO] cl client & exit /b 1 )

"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\fpcheck.exe out\fpcheck.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" ^
  ole32.lib oleaut32.lib wbemuuid.lib advapi32.lib kernel32.lib user32.lib
if errorlevel 1 ( echo [ERRO] link client & exit /b 1 )

echo [OK] Artefatos em %CD%\out:
dir /b out
endlocal
