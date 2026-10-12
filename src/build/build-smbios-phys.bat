@echo off
setlocal
set WDK=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c
set SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c
set SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c
set VER=10.0.28000.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC
for /d %%i in ("%VCDIR%\*") do set MSVC=%%i
set BIN=%MSVC%\bin\Hostx64\x64
"%BIN%\cl.exe" /nologo /O2 /W4 /WX /D_CRT_SECURE_NO_WARNINGS /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /Fesmbios-phys.exe smbios-phys.c /link /subsystem:console /machine:x64 /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" kernel32.lib ntdll.lib
