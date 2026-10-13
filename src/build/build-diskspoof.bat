@echo off
REM ==========================================================================
REM build-diskspoof.bat — build the DiskSpoof device-target storage filter
REM Output: src\build\out\DiskSpoof.sys
REM ==========================================================================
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

if not exist "%WDK%\Include\%VER%\km\ntddk.h" (echo [ERROR] WDK headers not found & exit /b 1)
if not exist "%BIN%\cl.exe" (echo [ERROR] cl.exe not found & exit /b 1)
if not exist "%BIN%\link.exe" (echo [ERROR] link.exe not found & exit /b 1)

if not exist out mkdir out

if exist out\DiskSpoof.sys del /q out\DiskSpoof.sys
if exist out\DiskSpoof.pdb del /q out\DiskSpoof.pdb
if exist out\diskspoof.obj del /q out\diskspoof.obj

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include"
set FLAGS=/nologo /kernel /GS- /W3 /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DDS_LEVEL=2

echo [1/2] compiling diskspoof.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\diskspoof.obj /c ..\diskspoof\diskspoof.c
if errorlevel 1 (echo [ERROR] diskspoof.c & exit /b 1)

echo [2/2] linking DiskSpoof.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /debug /pdb:out\DiskSpoof.pdb ^
  /out:out\DiskSpoof.sys out\diskspoof.obj ^
  /LIBPATH:%LIBKM% ntoskrnl.lib hal.lib wdmsec.lib BufferOverflowFastFailK.lib
if errorlevel 1 (echo [ERROR] link DiskSpoof.sys & exit /b 1)

if not exist out\DiskSpoof.sys (echo [ERROR] missing DiskSpoof.sys & exit /b 1)
for %%F in (out\DiskSpoof.sys) do echo [OK] %%~nxF %%~zF bytes
exit /b 0
