@echo off
rem install-proxy.bat — instala a DLL de carga (proxy WebView2Loader) na pasta do cliente.
rem EXIGE o cliente FECHADO (o arquivo fica mapeado enquanto o processo vive).
rem Reversao: execute restore-proxy.bat (ou copie WebView2Loader.dll.orig de volta).
setlocal
set "V=%LOCALAPPDATA%\Fishstrap\Versions\version-4ea8e85481e34f46"
set "BAK=%HV_ROOT%"
if "%BAK%"=="" set "BAK=C:\hv"

if not exist "%V%\RobloxPlayerBeta.exe" ( echo FALHA: pasta do cliente nao encontrada: %V% & exit /b 1 )
tasklist /fi "imagename eq RobloxPlayerBeta.exe" | find /i "RobloxPlayerBeta.exe" >nul
if not errorlevel 1 ( echo FALHA: cliente ABERTO. Feche o Roblox antes de instalar. & exit /b 2 )

if not exist "%BAK%\backup\WebView2Loader.dll.orig" (
  copy /y "%V%\WebView2Loader.dll" "%BAK%\backup\WebView2Loader.dll.orig" >nul
  echo backup criado: %BAK%\backup\WebView2Loader.dll.orig
)
if not exist "%V%\WebView2Loader_orig.dll" copy /y "%BAK%\backup\WebView2Loader.dll.orig" "%V%\WebView2Loader_orig.dll" >nul
copy /y "%BAK%\WebView2Loader.dll" "%V%\WebView2Loader.dll" >nul
echo INSTALADO: %V%\WebView2Loader.dll (proxy) + WebView2Loader_orig.dll (original)
echo Proximo start do cliente carrega a DLL e escreve C:\hv\webview2-proxy.log
endlocal