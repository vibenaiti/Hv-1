@echo off
rem build-rbxcc.bat — compila a ponte rbxcc.exe (C puro, sem dependencia de Lua).
rem Usa vcvars64 para INCLUDE/LIB; os json5 sao copiados para a raiz junto do exe.
setlocal
if "%HV_ROOT%"=="" set "HV_ROOT=C:\hv"
if "%OUT%"=="" set "OUT=%HV_ROOT%\rbxcc.exe"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" ( echo VCVARS-NAO-ENCONTRADO & exit /b 1 )
call "%VCVARS%" >nul
if errorlevel 1 ( echo VCVARS-FAIL & exit /b 1 )

set "TOOL=%~dp0..\tool\rbxcc"
cl.exe /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS "%TOOL%\rbxcc.c" /Fe"%OUT%"
if errorlevel 1 ( echo BUILD-FAIL & exit /b 1 )
copy /y "%TOOL%\luau2lua.json5" "%HV_ROOT%\luau2lua.json5" >nul
copy /y "%TOOL%\bundle.json5" "%HV_ROOT%\bundle.json5" >nul
echo BUILD-OK %OUT%
