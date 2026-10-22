@echo off
setlocal EnableExtensions EnableDelayedExpansion
set WDK_ROOT=C:\hv\wdk
set MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
set VER=10.0.28000.0

set WDK=%WDK_ROOT%\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c

for /d %%i in ("%MSVC_ROOT%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64
set LIBKM=%WDK%\Lib\%VER%\km\x64

set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%MSVC%\include"
set FLAGS=/nologo /kernel /GS- /W4 /WX /O2 /D_AMD64_=1

if not exist C:\hvstack_v2\logs mkdir C:\hvstack_v2\logs

"%BIN%\cl.exe" %FLAGS% %INC% /c /FoC:\hvstack_v2\tools\t_system_module.obj C:\hvstack_v2\tools\t_system_module.c
if errorlevel 1 exit /b 1

"%BIN%\link.exe" /nologo /driver /entry:DriverEntry /subsystem:native /machine:x64 /incremental:no /nodefaultlib /debug /out:C:\hvstack_v2\tools\t_system_module.sys C:\hvstack_v2\tools\t_system_module.obj /LIBPATH:%LIBKM% ntoskrnl.lib
if errorlevel 1 exit /b 1

echo [OK] t_system_module.sys built
