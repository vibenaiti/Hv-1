@echo off
rem build-hvdr.bat - compila SO' hv_dr.exe (+ dr_manager.cpp). Existe porque build-flash.bat para no
rem dr_interceptor.dll quando ela esta' carregada em algum alvo (arquivo travado).
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "SRC=%~dp0..\tool\probes"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" ^
  "%SRC%\hv_dr.cpp" "%SRC%\dr_manager.cpp" "%SRC%\luau_resolver.cpp" "%SRC%\luau_xref_scanner.cpp" "%SRC%\tobject_mapper.cpp" "%SRC%\lua_candidate_validator.cpp" "%SRC%\snippet_executor.cpp" "%SRC%\state_calibrator.cpp" "%SRC%\pfunc_resolver.cpp" "%SRC%\lua_executor.cpp" "%SRC%\abi_fault_isolator.cpp" "%SRC%\callinfo_fingerprinter.cpp" "%SRC%\call_stub.cpp" "%SRC%\vtable_walker.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_dr.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib psapi.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_DR & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_dr.exe