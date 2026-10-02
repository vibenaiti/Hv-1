@echo off
setlocal EnableExtensions
cd /d "%~dp0"
set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
set MSVC=
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC ( echo [ERROR] MSVC not found & exit /b 1 )
set BIN=%MSVC%\bin\Hostx64\x64
set INC=/I"%WDK%\Include\%VER%\km" /I"%WDK%\Include\%VER%\km\crt" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include"
if not defined MS_DEBUG set MS_DEBUG=1
if not exist out mkdir out
REM Delete stale output: a failed build must not leave a deployable old SYS.
if exist out\MacSpoof.sys del /q out\MacSpoof.sys
if exist out\macspoof.obj del /q out\macspoof.obj
if exist out\MacSpoof.sys exit /b 1

echo [1/2] MacSpoof control baseline, DBG=%MS_DEBUG%...
"%BIN%\cl.exe" /nologo /kernel /GS /W4 /WX /wd4324 /O2 /D_AMD64_=1 /DPOOL_NX_OPTIN=1 /DNDIS60=1 /DDBG=%MS_DEBUG% %INC% /Foout\macspoof.obj /c ..\macspoof\macspoof.c
if errorlevel 1 ( echo [ERROR] compile & exit /b 1 )
echo [2/2] link MacSpoof.sys...
"%BIN%\link.exe" /nologo /driver /entry:GsDriverEntry /subsystem:native /machine:x64 /incremental:no /nodefaultlib /out:out\MacSpoof.sys out\macspoof.obj /LIBPATH:"%WDK%\Lib\%VER%\km\x64" /LIBPATH:"%SDKX64%\ucrt\x64" ntoskrnl.lib ndis.lib BufferOverflowFastFailK.lib
if errorlevel 1 ( echo [ERROR] link & exit /b 1 )

echo [OK] out\MacSpoof.sys

REM Copy to common build output for install script
if not exist ..\build\out mkdir ..\build\out
copy out\MacSpoof.sys ..\build\out\MacSpoof.sys >nul
exit /b 0