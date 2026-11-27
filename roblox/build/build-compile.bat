@echo off
rem build-compile.bat - compila hv_compile.exe (ponte rbx_compiler + Luau pinada em %LUAU_OBJ%).
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%LUAU_ROOT%"=="" set "LUAU_ROOT=%HV_ROOT%\luau"
if "%LUAU_OBJ%"==""  set "LUAU_OBJ=%HV_ROOT%\luau-obj"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "LU=%LUAU_ROOT%"
set "SRC=%~dp0..\tool\probes"
set "SRCINC=/I%~dp0..\src /I%~dp0..\include"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
set "INC=%INC% /I"%LU%\Common\include" /I"%LU%\Ast\include" /I"%LU%\Config\include" /I"%LU%\Bytecode\include" /I"%LU%\Compiler\include" /I"%LU%\VM\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /wd4996 %INC% %SRCINC% ^
  "%SRC%\hv_compile.cpp" "%~dp0..\src\rbx_compiler.cpp" "@%LUAU_OBJ%\objs.rsp" ^
  /Fe"%HV_ROOT%\hv_compile.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL-HV_COMPILE & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_compile.exe
