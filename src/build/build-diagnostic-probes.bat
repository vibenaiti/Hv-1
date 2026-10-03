@echo off
REM Builds read-only user-mode probes used by the runtime validation.
setlocal EnableDelayedExpansion
cd /d %~dp0

set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC ( echo [ERRO] MSVC nao encontrado & exit /b 1 )
set BIN=%MSVC%\bin\Hostx64\x64
set INC=/I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include"
set LIBS=/LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"

mkdir out 2>nul

echo [1/4] compile cpuid_svm_probe...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 %INC% ^
  /Foout\cpuid_svm_probe.obj /c ..\tests\cpuid_svm_probe.cpp
if errorlevel 1 ( echo [ERRO] cpuid_svm_probe compile & exit /b 1 )

echo [2/4] link cpuid_svm_probe...
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\cpuid_svm_probe.exe out\cpuid_svm_probe.obj %LIBS% kernel32.lib
if errorlevel 1 ( echo [ERRO] cpuid_svm_probe link & exit /b 1 )

echo [3/4] compile auxctl_probe...
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 %INC% ^
  /Foout\auxctl_probe.obj /c ..\tests\auxctl_probe.cpp
if errorlevel 1 ( echo [ERRO] auxctl_probe compile & exit /b 1 )

echo [4/4] link auxctl_probe...
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\auxctl_probe.exe out\auxctl_probe.obj %LIBS% kernel32.lib
if errorlevel 1 ( echo [ERRO] auxctl_probe link & exit /b 1 )

echo [OK] diagnostic probes
exit /b 0
