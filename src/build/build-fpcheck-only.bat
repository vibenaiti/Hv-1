@echo off
setlocal EnableExtensions
cd /d %~dp0
set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
if not defined MSVC (echo ERROR MSVC not found & exit /b 1)
set BIN=%MSVC%\bin\Hostx64\x64
"%BIN%\cl.exe" /nologo /EHsc /std:c++17 /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS ^
  /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" ^
  /Foout\fpcheck.obj /c ..\client\fpcheck.cpp
if errorlevel 1 exit /b 1
"%BIN%\link.exe" /nologo /subsystem:console /machine:x64 /incremental:no ^
  /out:out\fpcheck.exe out\fpcheck.obj ^
  /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" ^
  ole32.lib oleaut32.lib wbemuuid.lib advapi32.lib kernel32.lib user32.lib
exit /b %ERRORLEVEL%
