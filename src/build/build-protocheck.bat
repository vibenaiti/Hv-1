@echo off
REM build-protocheck.bat — compila protocheck.exe (probe NVMe admin channels)
setlocal EnableDelayedExpansion
cd /d %~dp0

set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
set BIN=%MSVC%\bin\Hostx64\x64

mkdir out 2>nul
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" ^
  /Foout\protocheck.obj /c ..\client\protocheck.cpp
if errorlevel 1 ( echo [ERRO] cl & exit /b 1 )
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\protocheck.exe out\protocheck.obj ^
  /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" kernel32.lib
if errorlevel 1 ( echo [ERRO] link & exit /b 1 )
echo [OK] out\protocheck.exe
endlocal
