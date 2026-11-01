@echo off
set "MSVC_ROOT=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
for /d %%i in ("%MSVC_ROOT%\*") do set "MSVC=%%i"
set "SDK=C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c"
set "SDKX64=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721\c"
set "VER=10.0.28000.0"
set "LUASRC=C:\hv\lua-5.4.8\src"
set "LUAFILES=%LUASRC%\lapi.c %LUASRC%\lauxlib.c %LUASRC%\lbaselib.c %LUASRC%\lcode.c %LUASRC%\lcorolib.c %LUASRC%\lctype.c %LUASRC%\ldblib.c %LUASRC%\ldebug.c %LUASRC%\ldo.c %LUASRC%\ldump.c %LUASRC%\lfunc.c %LUASRC%\lgc.c %LUASRC%\linit.c %LUASRC%\liolib.c %LUASRC%\llex.c %LUASRC%\lmathlib.c %LUASRC%\lmem.c %LUASRC%\loadlib.c %LUASRC%\lobject.c %LUASRC%\lopcodes.c %LUASRC%\loslib.c %LUASRC%\lparser.c %LUASRC%\lstate.c %LUASRC%\lstring.c %LUASRC%\lstrlib.c %LUASRC%\ltable.c %LUASRC%\ltablib.c %LUASRC%\ltm.c %LUASRC%\lundump.c %LUASRC%\lutf8lib.c %LUASRC%\lvm.c %LUASRC%\lzio.c"
"%MSVC%\bin\Hostx64\x64\cl.exe" /nologo /O2 /W3 /I"%SDK%\Include\%VER%\um" /I"%SDK%\Include\%VER%\shared" /I"%SDK%\Include\%VER%\winrt" /I"%SDK%\Include\%VER%\ucrt" /I"%MSVC%\include" /I"C:\hv\work-65e\src\products\mo_vanguard\inc" /I"%LUASRC%" C:\hv\work-65e\src\tools\tests\mo-rbx-ui.c %LUAFILES% /FeC:\hv\mo-rbx-ui.exe /link /LIBPATH:"%SDKX64%\um\x64" /LIBPATH:"%SDKX64%\ucrt\x64" /LIBPATH:"%MSVC%\lib\x64" /SUBSYSTEM:WINDOWS /ENTRY:WinMainCRTStartup
