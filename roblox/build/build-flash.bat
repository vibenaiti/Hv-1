@echo off
rem build-flash.bat - compila SO' hv_b1.exe (o build-probe.bat completo reconstroi mo-client.dll e
rem mudaria o hash do binario publicado, que o verify-all confere). Mesmas flags do build canonico.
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
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%SRC%\hv_b1.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_b1.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_B1 & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_b1.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\flashvictim.cpp" /Fe"%HV_ROOT%\flashvictim.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-FLASHVICTIM & exit /b 1 )
echo BUILD-OK %HV_ROOT%\flashvictim.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%SRC%\hv_snoop.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_snoop.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_SNOOP & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_snoop.exe
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /LD /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\dr_interceptor.cpp" /Fe"%HV_ROOT%\dr_interceptor.dll" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" /DLL
if errorlevel 1 ( echo BUILD-FAIL-DR_INTERCEPTOR & exit /b 1 )
echo BUILD-OK %HV_ROOT%\dr_interceptor.dll

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% /I"%HV_ROOT%\hde64" "%SRC%\hv_dr.cpp" "%SRC%\dr_manager.cpp" "%HV_ROOT%\hde64\hde64.c" /Fe"%HV_ROOT%\hv_dr.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-HV_DR & exit /b 1 )
echo BUILD-OK %HV_ROOT%\hv_dr.exe

"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /W3 /wd4996 %INC% "%SRC%\drvictim.cpp" /Fe"%HV_ROOT%\drvictim.exe" ^
  /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" user32.lib
if errorlevel 1 ( echo BUILD-FAIL-DRVICTIM & exit /b 1 )
echo BUILD-OK %HV_ROOT%\drvictim.exe
