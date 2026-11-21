@echo off
rem build-native.bat — build do hv1_native.dll (hv-1 v1.12, modulo nativo / In-Process LVL2).
rem Mesmas fontes do host, MENOS o entry point (mo-rbx-host.cpp) e MAIS hv1_native.cpp + MinHook.
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%LUAU_ROOT%"=="" set "LUAU_ROOT=%HV_ROOT%\luau"
if "%LUAU_OBJ%"==""  set "LUAU_OBJ=%HV_ROOT%\luau-obj"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
if "%OUT%"==""       set "OUT=%HV_ROOT%\hv1_native.dll"

for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )
if not exist "%LUAU_OBJ%\v_lapi.obj" ( echo LUAU-OBJ-AUSENTE & exit /b 1 )
if not exist "%HV_ROOT%\minhook\include\MinHook.h" ( echo MINHOOK-AUSENTE & exit /b 1 )

set "SRC=%~dp0..\src"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
set "INC=%INC% /I"%HV_ROOT%\work-65e\src\products\mo_vanguard\inc" /I"%LUAU_ROOT%\VM\include" /I"%LUAU_ROOT%\Compiler\include" /I"%LUAU_ROOT%\Ast\include" /I"%LUAU_ROOT%\Common\include" /I"%LUAU_ROOT%\Bytecode\include" /I"%LUAU_ROOT%\Config\include" /I"%LUAU_ROOT%\Inliner\include" /I"%HV_ROOT%\minhook\include" /I"%~dp0..\include""

set "FILES=%SRC%\rbx_core.cpp %SRC%\rbx_task.cpp %SRC%\rbx_modules.cpp %SRC%\rbx_compiler.cpp %SRC%\mod_fs.cpp %SRC%\mod_crypt.cpp %SRC%\mod_http.cpp %SRC%\mod_env.cpp %SRC%\mod_console.cpp %SRC%\mod_input.cpp %SRC%\mod_misc.cpp %SRC%\mod_debug.cpp %SRC%\mod_bit.cpp %SRC%\mod_instance.cpp %SRC%\rbx_debugger.cpp %SRC%\rbx_market.cpp %SRC%\rbx_composer.cpp %SRC%\rbx_composer_lua.cpp %SRC%\rbx_profiler.cpp %SRC%\rbx_integrity.cpp %SRC%\rbx_telemetry.cpp %SRC%\rbx_sandbox.cpp %SRC%\rbx_editor.cpp %SRC%\rbx_cloud.cpp %SRC%\rbx_analytics.cpp %SRC%\rbx_platform_lua.cpp %SRC%\rbx_panel.cpp %SRC%\rbx_docs.cpp %SRC%\rbx_update.cpp %SRC%\rbx_wavedbg.cpp %SRC%\rbx_adapter.cpp %SRC%\rbx_adapter_lua.cpp %SRC%\rbx_bridge.cpp %SRC%\rbx_slots_render.cpp %SRC%\rbx_waves.cpp %SRC%\hv1_native.cpp"

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /Brepro /MT /EHsc /std:c++17 /W3 /wd4996 /D_CRT_SECURE_NO_WARNINGS %INC% %FILES% @%LUAU_OBJ%\objs.rsp /Fe"%OUT%" /link "%HV_ROOT%\minhook.lib" /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" winhttp.lib wininet.lib bcrypt.lib user32.lib advapi32.lib ole32.lib gdi32.lib ws2_32.lib winmm.lib
if errorlevel 1 ( echo BUILD-FAIL & exit /b 1 )
echo BUILD-OK %OUT%
powershell -NoProfile -Command "(Get-FileHash '%OUT%' -Algorithm SHA256).Hash.ToLower()"
