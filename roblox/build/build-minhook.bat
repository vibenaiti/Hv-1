@echo off
rem build-minhook.bat - compila MinHook (MIT, TsudaKageyu) como lib estatica para o payload.
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "MH=%HV_ROOT%\minhook"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I"%MH%\include" /I"%MH%\src" /I"%MH%\src\hde""
set "OUT=%HV_ROOT%\minhook-obj"
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%"
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /c /O2 /MT /GS- /W0 %INC% "%MH%\src\buffer.c" "%MH%\src\hook.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde64.c"
if errorlevel 1 ( echo BUILD-FAIL-MINHOOK & exit /b 1 )
"%MSVC%\bin\Hostx64\x64\lib.exe" /nologo /OUT:"%HV_ROOT%\minhook.lib" buffer.obj hook.obj trampoline.obj hde64.obj
if errorlevel 1 ( echo BUILD-FAIL-MINHOOK-LIB & exit /b 1 )
echo BUILD-OK %HV_ROOT%\minhook.lib
