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
rem include do repo (rbx_bytecode_enc.h = tabelas de opcode do cliente; o scanner de concat precisa
rem decodificar o byte de opcode porque o blob do cliente NAO carrega opcodes crus)
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I"%~dp0..\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" ^
  "%SRC%\hv_dr.cpp" "%SRC%\dr_manager.cpp" "%SRC%\luau_resolver.cpp" "%SRC%\luau_xref_scanner.cpp" "%SRC%\tobject_mapper.cpp" "%SRC%\lua_candidate_validator.cpp" "%SRC%\snippet_executor.cpp" "%SRC%\state_calibrator.cpp" "%SRC%\pfunc_resolver.cpp" "%SRC%\lua_executor.cpp" "%SRC%\abi_fault_isolator.cpp" "%SRC%\callinfo_fingerprinter.cpp" "%SRC%\production_runner.cpp" "%SRC%\rva_calibrator.cpp" "%SRC%\build_detector.cpp" "%SRC%\content_anchor_scanner.cpp" "%SRC%\gt_reconstructor.cpp" "%SRC%\bootstrap_waiter.cpp" "%SRC%\state_fingerprinter.cpp" "%SRC%\production_optimizer.cpp" "%SRC%\scenario_handler.cpp" "%SRC%\telemetry_collector.cpp" "%SRC%\call_stub.cpp" "%SRC%\vtable_walker.cpp" "%~dp0..\src\rbx_composer.cpp" "%~dp0..\src\rbx_editor.cpp" "%~dp0..\src\rbx_cloud.cpp" "%~dp0..\src\rbx_analytics.cpp" "%~dp0..\src\rbx_panel.cpp" "%~dp0..\src\rbx_docs.cpp" "%~dp0..\src\rbx_update.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_dr.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib psapi.lib version.lib winhttp.lib bcrypt.lib ws2_32.lib gdi32.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_DR & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_dr.exe

rem ---- alvo de CONTROLE (rcm_selftest): prova o instrumento sem cliente Roblox vivo.
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" ^
  "%SRC%\rcm_selftest.cpp" "%SRC%\rcm_vmlua.cpp" "%SRC%\lua_candidate_validator.cpp" "%SRC%\snippet_executor.cpp" ^
  "%SRC%\state_calibrator.cpp" "%SRC%\pfunc_resolver.cpp" "%SRC%\luau_xref_scanner.cpp" "%SRC%\tobject_mapper.cpp" ^
  "%SRC%\lua_executor.cpp" "%SRC%\abi_fault_isolator.cpp" "%SRC%\callinfo_fingerprinter.cpp" "%SRC%\production_runner.cpp" "%SRC%\rva_calibrator.cpp" "%SRC%\build_detector.cpp" "%SRC%\content_anchor_scanner.cpp" "%SRC%\gt_reconstructor.cpp" "%SRC%\bootstrap_waiter.cpp" "%SRC%\state_fingerprinter.cpp" "%SRC%\production_optimizer.cpp" "%SRC%\scenario_handler.cpp" "%SRC%\telemetry_collector.cpp" "%SRC%\luau_load_bridge.cpp" "%SRC%\luau_bait.cpp" ^
  "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\rcm_selftest.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib psapi.lib version.lib winhttp.lib bcrypt.lib ws2_32.lib gdi32.lib
if errorlevel 1 ( echo BUILD-FAIL-RCM_SELFTEST & exit /b 1 )
echo BUILD-OK %HV_ROOT%\rcm_selftest.exe

rem ---- scanner estrutural (lua_State sem RVA por build + AOB do Pfunc de f_call)
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" ^
  "%SRC%\state_scanner.cpp" "%SRC%\pfunc_resolver.cpp" "%SRC%\tobject_mapper.cpp" "%SRC%\build_detector.cpp" "%SRC%\rva_calibrator.cpp" "%SRC%\content_anchor_scanner.cpp" "%SRC%\gt_reconstructor.cpp" "%SRC%\bootstrap_waiter.cpp" "%SRC%\state_fingerprinter.cpp" "%SRC%\production_optimizer.cpp" "%SRC%\scenario_handler.cpp" "%SRC%\telemetry_collector.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\state_scanner.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib psapi.lib version.lib winhttp.lib bcrypt.lib ws2_32.lib gdi32.lib
if errorlevel 1 ( echo BUILD-FAIL-STATE_SCANNER & exit /b 1 )
echo BUILD-OK %HV_ROOT%\state_scanner.exe