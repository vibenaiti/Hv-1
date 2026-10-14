@echo off
setlocal EnableExtensions EnableDelayedExpansion

if not defined WDK_ROOT set WDK_ROOT=C:\hv\wdk
if not defined MSVC_ROOT set MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
set VER=10.0.28000.0

set SDK=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=%WDK_ROOT%\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c

for /d %%i in ("%MSVC_ROOT%\*") do set MSVC=%%i
if not defined MSVC (echo [ERROR] MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64

if not exist out mkdir out

del /q out\hvcstress.exe out\hvcstress.obj 2>nul

set INC=/I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include"
set LIBS=/LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"

"%BIN%\cl.exe" /nologo /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS %INC% /Foout\hvcstress.obj /Feout\hvcstress.exe hvcstress.c /link %LIBS%
if errorlevel 1 (echo [ERROR] hvcstress.c & exit /b 1)

for %%F in (out\hvcstress.exe) do echo [OK] %%~nxF %%~zF bytes
exit /b 0
