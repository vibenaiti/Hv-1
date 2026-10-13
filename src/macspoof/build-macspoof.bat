@echo off
REM build-macspoof.bat — NDIS 6 Lightweight Filter for MAC spoofing
REM
REM Override defaults via environment variables:
REM   WDK_ROOT          (default: C:\hv\wdk)
REM   MSVC_ROOT         (default: C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC)
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0

if not defined WDK_ROOT set WDK_ROOT=C:\hv\wdk
if not defined MSVC_ROOT set MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
set VER=10.0.28000.0

set WDK=%WDK_ROOT%\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c

for /d %%i in ("%MSVC_ROOT%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64
set LIBKM=%WDK%\Lib\%VER%\km\x64

if not exist "%WDK%\Include\%VER%\km\ndis.h" (echo [ERROR] WDK headers not found & exit /b 1)
if not exist "%BIN%\cl.exe" (echo [ERROR] cl.exe not found & exit /b 1)
if not exist "%BIN%\link.exe" (echo [ERROR] link.exe not found & exit /b 1)

if not exist out mkdir out

del /q out\*.obj out\macspoof.sys out\macspoof.pdb out\macspoof.map 2>nul

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include"
set FLAGS=/nologo /kernel /GS- /W4 /WX /wd4005 /wd4142 /wd4189 /wd4100 /wd4146 /wd4201 /wd4324 /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DNDIS630=1

echo [1/2] compiling macspoof.c...
"%BIN%\cl.exe" %FLAGS% %INC% /Foout\macspoof.obj /c macspoof.c
if errorlevel 1 (echo [ERROR] macspoof.c & exit /b 1)

echo [2/2] linking macspoof.sys...
"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native ^
  /machine:x64 /incremental:no /nodefaultlib ^
  /debug /pdb:out\macspoof.pdb /map:out\macspoof.map /mapinfo:exports ^
  /out:out\macspoof.sys ^
  out\macspoof.obj ^
  /LIBPATH:%LIBKM% ntoskrnl.lib hal.lib ndis.lib BufferOverflowFastFailK.lib
if errorlevel 1 (echo [ERROR] link macspoof.sys & exit /b 1)

for %%F in (out\macspoof.sys out\macspoof.pdb out\macspoof.map) do echo [OK] %%~nxF %%~zF bytes
exit /b 0
