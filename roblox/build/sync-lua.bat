@echo off
REM copia o Lua do repo para o runtime (sandbox do executor)
set REPO=%~dp0..
copy /Y "%REPO%\lua\compat.lua" "C:\hv\rbx-scripts\compat.lua" >nul
if errorlevel 1 (echo SYNC-FAIL & exit /b 1)
echo SYNC-OK C:\hv\rbx-scripts\compat.lua
