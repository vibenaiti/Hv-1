@echo off
REM ==========================================================================
REM sign-stageB.cmd — assina out\HvCore.sys com o cert de teste HvStackTest
REM (testsigning ON / Secure Boot OFF). Uso: sign-stageB.cmd
REM ==========================================================================
setlocal EnableDelayedExpansion
cd /d %~dp0
set TARGET=out\HvCore.sys
if not exist "%TARGET%" ( echo [ERRO] %TARGET% nao encontrado - rode build-stageB.bat & exit /b 1 )

set SIGNTOOL=
for /f "delims=" %%i in ('dir /s /b "C:\hv\wdk\signtool.exe" 2^>nul ^| findstr /i x64') do set SIGNTOOL=%%i
if not defined SIGNTOOL ( echo [ERRO] signtool.exe nao encontrado em C:\hv\wdk & exit /b 1 )

for /f "tokens=1" %%t in ('powershell -NoProfile -Command "(Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq 'CN=HvStackTest' } | Select-Object -First 1).Thumbprint"') do set THUMB=%%t
if not defined THUMB ( echo [ERRO] cert HvStackTest nao encontrado em Cert:\LocalMachine\My & exit /b 1 )

echo [i] sign: %TARGET% (thumb %THUMB%)
"%SIGNTOOL%" sign /fd sha256 /sm /sha1 %THUMB% %TARGET% >nul
if errorlevel 1 ( echo [ERRO] signtool sign falhou & exit /b 1 )
"%SIGNTOOL%" verify /pa %TARGET% >nul
if errorlevel 1 ( echo [ERRO] signtool verify falhou & exit /b 1 )
echo [OK] assinado e verificado: %TARGET%
endlocal & exit /b 0
