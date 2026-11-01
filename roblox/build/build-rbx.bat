@echo off
set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
set "SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
set "VER=10.0.28000.0"
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /W3 /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I"C:\hv\work-65e\src\products\mo_vanguard\inc" %1 /FeC:\hv\mo-rbx.exe /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64"
