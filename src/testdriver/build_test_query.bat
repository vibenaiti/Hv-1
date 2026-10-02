@echo off
REM Build test query user-mode program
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

set INC=/I"%WDK%\Include\%VER%\um" /I"%WDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include"
set LIBUCRT="%SDKX64%\ucrt\x64"
set LIBUM="%WDK%\Lib\%VER%\um\x64"

echo [1/1] Compile query_perm.exe...
"%BIN%\cl.exe" /nologo /O2 /Wall /D_UNICODE /DUNICODE %INC% ^
  /Foquery_perm.obj /c query_perm.c
if errorlevel 1 ( echo [ERRO] cl query_perm & exit /b 1 )

echo [2/2] Link query_perm.exe...
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:query_perm.exe query_perm.obj ^
  /LIBPATH:%LIBUM% /LIBPATH:%LIBUCRT% ^
  ndisuio.lib setupapi.lib kernel32.lib user32.lib advapi32.lib
if errorlevel 1 ( echo [ERRO] link query_perm & exit /b 1 )

echo [OK] query_perm.exe
endlocal & exit /b 0
