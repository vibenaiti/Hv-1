@echo off
REM ===========================================================================
REM  hvcompat.cmd -- orquestrador do HARNESS DE COMPATIBILIDADE HV-2
REM
REM  uso:  hvcompat.cmd <url|arquivo> [live|host] [--strict] [--deep] [--budget N]
REM
REM  ex.:  hvcompat.cmd https://exemplo/script.lua live
REM        hvcompat.cmd C:\hv\proto\tests\t_C_inprocess.lua host
REM
REM  live = executor no painel (via hv2ctl, exige mo-rbx-ui.exe rodando)
REM  host = mo-rbx-host.exe --exec (offline; NAO tem `game`)
REM ===========================================================================
setlocal
set HERE=%~dp0

set PY=
for %%P in ("%APPDATA%\uv\python\cpython-3.11-windows-x86_64-none\python.exe" "py.exe" "python.exe") do (
  if not defined PY (
    %%~P -c "print(1)" >nul 2>nul && set PY=%%~P
  )
)
if not defined PY (
  echo [hvcompat] nenhum python funcional encontrado ^(uv, py, python^).
  exit /b 2
)

REM 2o argumento posicional 'live'/'host' vira --runner (o .py exige a flag)
if /i "%~2"=="live" (
  "%PY%" "%HERE%hvcompat.py" "%~1" --runner live %3 %4 %5 %6 %7 %8 %9
  exit /b %ERRORLEVEL%
)
if /i "%~2"=="host" (
  "%PY%" "%HERE%hvcompat.py" "%~1" --runner host %3 %4 %5 %6 %7 %8 %9
  exit /b %ERRORLEVEL%
)

"%PY%" "%HERE%hvcompat.py" %*
exit /b %ERRORLEVEL%
