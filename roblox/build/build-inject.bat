@echo off
rem build-inject.bat — build do mo-inject.exe (injetor) e mo-client.dll (payload injetado).
rem Nao depende do Luau: usa so o SDK/MSVC, para ser rapido e robusto.
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
if "%SW3%"==""        set "SW3=%HV_ROOT%\SysWhispers3"
if not exist "%SW3%\syscalls.c" ( echo SYSWHISPERS-NAO-GERADO & exit /b 1 )

for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )

set "SRC=%~dp0..\src"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I"%SW3%""

"%MSVC%\bin\Hostx64\x64\ml64.exe" /nologo /c /Fo"%HV_ROOT%\syscalls.obj" "%SW3%\syscalls-asm.x64.asm"
if errorlevel 1 ( echo BUILD-FAIL-ASM & exit /b 1 )
"%MSVC%\bin\Hostx64\x64\ml64.exe" /nologo /c /Fo"%HV_ROOT%\hv_syscalls.obj" "%SRC%\hv_syscalls.asm"
if errorlevel 1 ( echo BUILD-FAIL-ASM2 & exit /b 1 )

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\mo-inject.cpp" "%SW3%\syscalls.c" "%HV_ROOT%\syscalls.obj" "%HV_ROOT%\hv_syscalls.obj" /Fe"%HV_ROOT%\mo-inject.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL-INJECT & exit /b 1 )
echo BUILD-OK %HV_ROOT%\mo-inject.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\mo-client.cpp" /Fe"%HV_ROOT%\mo-client.dll" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" /DLL
if errorlevel 1 ( echo BUILD-FAIL-CLIENT & exit /b 1 )
echo BUILD-OK %HV_ROOT%\mo-client.dll
