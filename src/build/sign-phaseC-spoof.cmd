@echo off
setlocal
set SYS=%~dp0out\HvCore_v2.sys
set CTL=%~dp0out\hvctl_phaseC.exe

REM Override certificate subject via HV_TEST_CERT_NAME (default: HvStackTest)
if not defined HV_TEST_CERT_NAME set HV_TEST_CERT_NAME=HvStackTest

if not exist "%SYS%" (
  echo ERROR: %SYS% not found
  exit /b 1
)

REM Try WDK signtool first, then SDK signtool, then fall back to PATH.
if exist "%WDK_ROOT%\bin\10.0.28000.0\x64\signtool.exe" (
  set SIGNTOOL=%WDK_ROOT%\bin\10.0.28000.0\x64\signtool.exe
) else if exist "%ProgramFiles(x86)%\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe" (
  set SIGNTOOL=%ProgramFiles(x86)%\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe
) else (
  set SIGNTOOL=signtool.exe
)

"%SIGNTOOL%" sign /v /sm /s My /n "%HV_TEST_CERT_NAME%" /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 "%SYS%"
if errorlevel 1 exit /b 1

if exist "%CTL%" (
  "%SIGNTOOL%" sign /v /sm /s My /n "%HV_TEST_CERT_NAME%" /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 "%CTL%"
)

echo SIGN OK
