@echo off
rem build-injector-apc.bat — v1.16: compila tool/injector_apc.cpp (injecao por QueueUserAPC).
rem Nao depende do Luau nem do MinHook: so' SDK/MSVC + advapi/kernel32.
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% ^
  "%~dp0..\tool\injector_apc.cpp" /Fe"%HV_ROOT%\injector_apc.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib kernel32.lib
if errorlevel 1 ( echo BUILD-FAIL-INJECTOR-APC & exit /b 1 )
echo BUILD-OK %HV_ROOT%\injector_apc.exe
