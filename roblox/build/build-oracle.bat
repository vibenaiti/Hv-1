@echo off
rem build-oracle.bat - ORDEM v1.46 D1 fase 1: compila o ORACULO (offsets medidos) e liga com o Luau do repo.
rem Mesmo SDK/INC/flags de build-host.bat. Acrescenta %LUAU_ROOT%\VM\src (headers INTERNOS: lstate.h/lobject.h/ltable.h).
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%LUAU_ROOT%"=="" set "LUAU_ROOT=%HV_ROOT%\luau"
if "%LUAU_OBJ%"==""  set "LUAU_OBJ=%HV_ROOT%\luau-obj"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
if "%OUT%"==""       set "OUT=%HV_ROOT%\oracle_layout.exe"

for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )
if not exist "%LUAU_OBJ%\objs.rsp" ( echo LUAU-OBJ-AUSENTE & exit /b 1 )

set "PROBES=%~dp0..\tool\probes"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
set "INC=%INC% /I"%LUAU_ROOT%\VM\include" /I"%LUAU_ROOT%\VM\src" /I"%LUAU_ROOT%\Compiler\include" /I"%LUAU_ROOT%\Ast\include" /I"%LUAU_ROOT%\Common\include" /I"%LUAU_ROOT%\Bytecode\include" /I"%LUAU_ROOT%\Config\include" /I"%LUAU_ROOT%\Inliner\include""

del /q "%OUT%" 2>nul
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /Brepro /MT /EHsc /std:c++17 /W3 /wd4996 /D_CRT_SECURE_NO_WARNINGS %INC% "%PROBES%\oracle_layout.cpp" @%LUAU_OBJ%\objs.rsp /Fe"%OUT%" /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib advapi32.lib ole32.lib gdi32.lib ws2_32.lib winmm.lib bcrypt.lib
if errorlevel 1 ( echo BUILD-FAIL & exit /b 1 )
if not exist "%OUT%" ( echo BUILD-FAIL-SEM-EXE & exit /b 1 )
echo BUILD-OK %OUT%
endlocal
