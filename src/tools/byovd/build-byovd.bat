@echo off
REM build-byovd.bat — compila byovd-phys.exe (user-mode) com o toolchain da bancada.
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
set LIBUM="%SDKX64%\um\x64"
set LIBUCRT="%SDKX64%\ucrt\x64"

if not exist out mkdir out

"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" ^
  /Foout\byovd-phys.obj /c byovd-phys.c
if errorlevel 1 (echo [ERROR] cl byovd-phys.c & exit /b 1)
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\byovd-phys.exe out\byovd-phys.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% /LIBPATH:"%MSVC%\lib\x64" kernel32.lib advapi32.lib
if errorlevel 1 (echo [ERROR] link byovd-phys & exit /b 1)
echo [OK] out\byovd-phys.exe
exit /b 0
