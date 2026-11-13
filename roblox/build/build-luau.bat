@echo off
rem build-luau.bat — compila a VM Luau pinada (release/745) em objetos reutilizaveis.
rem Gera %LUAU_OBJ%\*.obj + objs.rsp, consumidos por build-host.bat e build-ui.bat.
rem Fonte: https://github.com/luau-lang/luau  commit 2a3d8937c19c8fd9f7b72b6ec9068c62760e6588
rem ("Sync to upstream/release/745") — mesma familia do client Roblox 0.745.x.
setlocal enabledelayedexpansion
if "%HV_ROOT%"==""   set "HV_ROOT=C:\hv"
if "%LUAU_ROOT%"=="" set "LUAU_ROOT=%HV_ROOT%\luau"
if "%LUAU_OBJ%"==""  set "LUAU_OBJ=%HV_ROOT%\luau-obj"
if "%VER%"==""       set "VER=10.0.28000.0"
if "%SDK%"==""       set "SDK=%HV_ROOT%\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
if "%MSVC_ROOT%"=="" set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
if not exist "%MSVC%\bin\Hostx64\x64\cl.exe" ( echo MSVC-NAO-ENCONTRADO & exit /b 1 )
if not exist "%LUAU_ROOT%\VM\src\lapi.cpp" ( echo LUAU-FONTE-AUSENTE: clone luau release/745 em %LUAU_ROOT% & exit /b 1 )
if not exist "%LUAU_OBJ%" mkdir "%LUAU_OBJ%"

set "LU=%LUAU_ROOT%"
set "INC=/I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include""
set "INC=%INC% /I"%LU%\Common\include" /I"%LU%\Ast\include" /I"%LU%\Ast\src" /I"%LU%\Config\include" /I"%LU%\Bytecode\include" /I"%LU%\Bytecode\src" /I"%LU%\Compiler\include" /I"%LU%\Compiler\src" /I"%LU%\Inliner\include" /I"%LU%\Inliner\src" /I"%LU%\VM\include" /I"%LU%\VM\src" /I"%LU%\Require\include""

set FAILED=0
for %%f in ("%LU%\VM\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\v_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Ast\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\a_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Config\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\g_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Bytecode\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\b_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Compiler\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\c_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Inliner\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\i_%%~nf.obj" || set FAILED=1
)
for %%f in ("%LU%\Common\src\*.cpp") do (
  "%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /MT /EHsc /std:c++17 /c %INC% "%%f" /Fo"%LUAU_OBJ%\m_%%~nf.obj" || set FAILED=1
)
if %FAILED%==1 ( echo COMPILE-FAIL & exit /b 1 )

rem lista de objetos (response file: a linha de comando estoura o limite do cmd)
del /q "%LUAU_OBJ%\objs.rsp" 2>nul
for %%o in ("%LUAU_OBJ%\*.obj") do echo %%~o>> "%LUAU_OBJ%\objs.rsp"
echo LUAU-BUILD-OK %LUAU_OBJ%