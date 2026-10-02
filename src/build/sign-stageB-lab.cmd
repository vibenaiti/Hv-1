@echo off
REM ==========================================================================
REM sign-stageB-lab.cmd — sign and verify HvCoreLab.sys for the lab bench
REM Requires testsigning enabled and the existing HvStackTest certificate.
REM ==========================================================================
setlocal EnableExtensions EnableDelayedExpansion
cd /d %~dp0
set TARGET=out\HvCoreLab.sys
if not exist "%TARGET%" (echo [ERROR] %TARGET% not found & exit /b 1)

set SIGNTOOL=
for /f "delims=" %%i in ('dir /s /b "C:\hv\wdk\signtool.exe" 2^>nul ^| findstr /i x64') do set SIGNTOOL=%%i
if not defined SIGNTOOL (echo [ERROR] signtool.exe not found & exit /b 1)

set THUMB=
for /f "tokens=1" %%t in ('powershell -NoProfile -Command "(Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq 'CN=HvStackTest' } | Select-Object -First 1).Thumbprint"') do set THUMB=%%t
if not defined THUMB (echo [ERROR] HvStackTest certificate not found & exit /b 1)

echo [1/2] signing %TARGET%
"%SIGNTOOL%" sign /fd sha256 /sm /sha1 %THUMB% "%TARGET%"
if errorlevel 1 (echo [ERROR] signing failed & exit /b 1)

echo [2/2] verifying %TARGET%
"%SIGNTOOL%" verify /pa "%TARGET%"
if errorlevel 1 (echo [ERROR] verification failed & exit /b 1)
echo [OK] signed and verified: %TARGET%
exit /b 0
