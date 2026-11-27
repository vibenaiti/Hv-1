@echo off
rem hv2ctl-place-run - ORDEM v1.48 E1: `hv2ctl place-run` como PRODUTO (wrap do place_run.py).
rem Ciclo: autorar Script em ServerScriptService -> HttpEnabled na sessao -> play/stop -> evento no
rem listener + console + Source lido de volta -> sha_src==sha_readback -> JSON de uma linha.
rem Nao mexe em hv2ctl.exe (arquivo do outro escritor): esta e' uma ferramenta separada com o nome do
rem subcomando pedido.
set "PY=C:\Program Files\Blender Foundation\Blender 5.3\5.3\python\bin\python.exe"
if not exist "%PY%" set "PY=python"
set "TOOL=%~dp0..\tool\place_run.py"
if not exist "%TOOL%" set "TOOL=C:\Users\Administrator\work\hv-1\roblox\tool\place_run.py"
"%PY%" -u "%TOOL%" %*
exit /b %ERRORLEVEL%
