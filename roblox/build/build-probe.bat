@echo off
rem build-probe.bat - compila sondas de injecao (nao depende de Luau nem de SysWhispers).
setlocal
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%SDKX64%"==""    set "SDKX64=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )
set "SRC=%~dp0..\tool\probes"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\hv_probe.cpp" /Fe"%HV_ROOT%\hv_probe.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_probe.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\hv_hijack.cpp" /Fe"%HV_ROOT%\hv_hijack.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL-HIJACK & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_hijack.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\hv_ctxtest.cpp" /Fe"%HV_ROOT%\hv_ctxtest.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo BUILD-FAIL-CTXTEST & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_ctxtest.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%SRC%\hv_patch.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_patch.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-PATCH & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_patch.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\victim.cpp" /Fe"%HV_ROOT%\victim.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo AVISO-VICTIM-LOCKED )
echo BUILD-OK %HV_ROOT%\victim.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%~dp0..\tool\probes\hv_load.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_load.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-LOAD & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_load.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /MT /GS- /EHsc /W3 /wd4996 /Brepro %INC% /I"%HV_ROOT%\minhook\include" "%~dp0..\src\mo-client.cpp" /Fe"%HV_ROOT%\mo-client.dll" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" "%HV_ROOT%\minhook.lib" /DLL
if errorlevel 1 ( echo BUILD-FAIL-MOCLIENT & exit /b 1 )
echo BUILD-OK %HV_ROOT%\mo-client.dll

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /MT /EHsc /W3 /wd4996 %INC% "%~dp0..\src\webview2-proxy.cpp" /Fe"%HV_ROOT%\WebView2Loader.dll" ^
  /link /DEF:"%~dp0..\src\webview2-proxy.def" /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" /DLL
if errorlevel 1 ( echo BUILD-FAIL-PROXY & exit /b 1 )
echo BUILD-OK %HV_ROOT%\WebView2Loader.dll

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%~dp0..\tool\probes\proxyhost.cpp" /Fe"%HV_ROOT%\proxyhost.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo AVISO-PROXYHOST )
echo BUILD-OK %HV_ROOT%\proxyhost.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%~dp0..\tool\probes\hv_mem.cpp" /Fe"%HV_ROOT%\hv_mem.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo AVISO-HV_MEM )
echo BUILD-OK %HV_ROOT%\hv_mem.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%~dp0..\tool\probes\hv_watch.cpp" /Fe"%HV_ROOT%\hv_watch.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
if errorlevel 1 ( echo AVISO-HV_WATCH )
echo BUILD-OK %HV_ROOT%\hv_watch.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%~dp0..\tool\probes\hv_b1.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_b1.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_B1 & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_b1.exe
