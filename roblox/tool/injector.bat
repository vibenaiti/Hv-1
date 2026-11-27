@echo off
rem injector.bat — v1.15: carrega hv1_native.dll no RobloxPlayerBeta.exe REAL.
rem
rem Uso:  injector.bat [pid]
rem   sem pid: descobre o RobloxPlayerBeta.exe pela lista de processos.
rem Saida: a linha INJECT_OK (com remote_base/thread) ou INJECT_FAIL + o motivo EXATO.
rem
rem Historico medido nesta maquina (2026-11-18, pid 19904, cliente version-2c6fd5e09aaf4cfa via
rem Fishstrap, em jogo): INJECT_FAIL: modulo NAO carregado no alvo (thread wait=0 exit=0xC000071C)
rem = STATUS_INVALID_THREAD — o protetor (Hyperion/Byfron) recusa a thread remota. O modulo NAO aparece
rem em tasklist /M. Sem destravar isso (cliente desprotegido em ambiente de teste, ou loader oficial do
rem bootstrapper), nao ha' UI na tela: a Ponte cria no heap que ela alcanca, e o heap do cliente protegido
rem nao e' alcancavel por escrita remota + thread remota.
setlocal enabledelayedexpansion
set HVDIR=C:\hv
set HVDR=%HVDIR%\hv_dr.exe
set DLL=%HVDIR%\hv1_native.dll
set PID=%~1

if not exist "%HVDR%" ( echo INJECT_FAIL: %HVDR% ausente & exit /b 2 )
if not exist "%DLL%"   ( echo INJECT_FAIL: %DLL% ausente  & exit /b 2 )

if "%PID%"=="" (
  for /f "tokens=2 delims=," %%p in ('tasklist /FI "IMAGENAME eq RobloxPlayerBeta.exe" /FO CSV /NH ^| findstr /i RobloxPlayerBeta') do set PID=%%~p
)
if "%PID%"=="" ( echo INJECT_FAIL: RobloxPlayerBeta.exe nao esta rodando & exit /b 3 )

echo [injector] alvo pid=%PID% dll=%DLL%
"%HVDR%" --inject %PID%
set RC=%ERRORLEVEL%
echo [injector] hv_dr exit=%RC%
echo [injector] modulo no alvo:
tasklist /FI "PID eq %PID%" /M | findstr /i hv1_native.dll
if errorlevel 1 (echo [injector] INJECT_FAIL: hv1_native.dll NAO esta na lista de modulos) else (echo [injector] INJECT_OK: hv1_native.dll carregado)
exit /b %RC%
