@echo off
REM build-objenum.bat
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0
if not defined WDK_ROOT set WDK_ROOT=C:\hv\wdk
if not defined MSVC_ROOT set MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
set VER=10.0.28000.0
set SDK=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
for /d %%i in ("%MSVC_ROOT%\*") do set MSVC=%%i
set BIN=%MSVC%\bin\Hostx64\x64
if not exist out mkdir out
"%BIN%\cl.exe" /nologo /W3 /O2 /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /Foout\objenum.obj /c objenum.c
if errorlevel 1 exit /b 1
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /out:out\objenum.exe out\objenum.obj /LIBPATH:%SDKX64%\um\x64 /LIBPATH:%SDKX64%\ucrt\x64 /LIBPATH:"%MSVC%\lib\x64" kernel32.lib ntdll.lib
if errorlevel 1 exit /b 1
echo [OK] out\objenum.exe
