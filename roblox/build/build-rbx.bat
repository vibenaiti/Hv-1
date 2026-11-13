@echo off
rem build-rbx.bat — build do CLI mo-rbx.exe (leitura/escrita/radar pelo canal HV).
setlocal
if "%HV_ROOT%"=="" set "HV_ROOT=C:\hv"
if "%VER%"==""    set "VER=10.0.28000.0"
if "%SDK%"==""    set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"=="" set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
if "%OUT%"==""    set "OUT=%HV_ROOT%\mo-rbx.exe"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )

set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
set "INC=%INC% /I"%HV_ROOT%\work-65e\src\products\mo_vanguard\inc" /I"%~dp0..\include""

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS %INC% "%~dp0..\src\mo-rbx.c" /Fe"%OUT%" /link user32.lib /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL & exit /b 1 )
echo BUILD-OK %OUT%
