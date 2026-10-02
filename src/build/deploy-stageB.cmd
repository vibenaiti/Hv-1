@echo off
REM ==========================================================================
REM deploy-stageB.cmd — gate + sign + deploy do HvCore como DEMAND-START.
REM HvCore NUNCA e boot-start: risco zero de boot; carrega so via hvctl start.
REM Uso: deploy-stageB.cmd
REM ==========================================================================
setlocal
cd /d %~dp0

echo [1/4] gate de strings...
call gate-stageB.cmd out\HvCore.sys
if errorlevel 1 ( echo [ERRO] gate reprovou - deploy ABORTADO & exit /b 1 )

echo [2/4] assinatura...
call sign-stageB.cmd
if errorlevel 1 ( echo [ERRO] assinatura falhou - deploy ABORTADO & exit /b 1 )

echo [3/4] copia p/ System32\drivers...
copy /y out\HvCore.sys C:\Windows\System32\drivers\HvCore.sys >nul
if errorlevel 1 ( echo [ERRO] copy falhou (precisa de admin) & exit /b 1 )

echo [4/4] servico demand-start...
sc.exe query HvCore >nul 2>&1
if errorlevel 1 (
  sc.exe create HvCore type= kernel start= demand binPath= System32\drivers\HvCore.sys >nul
  if errorlevel 1 ( echo [ERRO] sc create falhou & exit /b 1 )
  echo [i] servico criado (demand)
) else (
  echo [i] servico ja existe - binario atualizado em drivers
)
sc.exe query HvCore | findstr /C:"STATE" /C:"START_TYPE"
echo [OK] deploy concluido. Teste: hvctl start ^| hvctl status ^| hvctl stop
endlocal & exit /b 0
