@echo off
rem build-dri2.bat - compila dr_interceptor.cpp para um NOME ALTERNATIVO (dr_i2.dll).
rem Existe porque a dr_interceptor.dll fica travada enquanto estiver carregada em algum alvo: sem
rem isso, iterar no handler exige matar o processo alvo so' para poder religar o .dll.
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "SRC=%~dp0..\tool\probes"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\dr_interceptor.cpp" /Fe"%HV_ROOT%\dr_i2.dll" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" /DLL
if errorlevel 1 ( echo BUILD-FAIL-DRI2 & exit /b 1 )
echo BUILD-OK %HV_ROOT%\dr_i2.dll