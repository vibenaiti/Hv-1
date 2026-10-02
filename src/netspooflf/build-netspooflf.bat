@echo off
REM ============================================================================
; WDK 10.0.28000.2526 + Visual Studio 2022 BuildTools
; ============================================================================

set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
set WDK_ROOT=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526
set SDK_ROOT=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721
set SRC=C:\hv\src\netspooflf

call %VCVARS% amd64

set INCLUDE=%WDK_ROOT%\c\include\10.0.28000.0\km;%WDK_ROOT%\c\include\10.0.28000.0\shared;%SDK_ROOT%\c\include\10.0.28000.0\ucrt;%SDK_ROOT%\c\include\10.0.28000.0\shared;%SDK_ROOT%\c\include\10.0.28000.0\um;%INCLUDE%
set LIB=%WDK_ROOT%\c\lib\10.0.28000.0\km\x64;%SDK_ROOT%\c\ucrt\x64;%SDK_ROOT%\c\lib\10.0.28000.0\um\x64;%LIB%

REM Compile
cl /c /nologo /W4 /O2 /Oi /GL /GS /Gy /Gw /Zi /Zc:inline /Zc:strictStrings /Zc:throwingNew /Zc:rvalueCast /Zc:forScope /Zc:implicitNoexcept ^
    /kernel /guard:cf /Qspectre ^
    /D _AMD64_ /D _M_AMD64 /D _WIN64 ^
    /D NTDDI_VERSION=0x0A0001B0 /D WINVER=0x0A00 /D _WIN32_WINNT=0x0A00 ^
    /D NDIS60 /D NDIS620 /D NDIS630 /D NDIS640 /D NDIS650 /D NDIS660 /D NDIS670 /D NDIS680 ^
    /I "%WDK_ROOT%\c\include\10.0.28000.0\km" ^
    /I "%WDK_ROOT%\c\include\10.0.28000.0\shared" ^
    /I "%SDK_ROOT%\c\include\10.0.28000.0\ucrt" ^
    /I "%SDK_ROOT%\c\include\10.0.28000.0\shared" netspooflf.c

if %ERRORLEVEL% NEQ 0 (
    echo Compile FAILED
    exit /b 1
)

REM Link
link /nologo /driver /subsystem:native,10.0 /entry:DriverEntry /kernel /guard:cf /NXCOMPAT /DYNAMICBASE ^
    /RELEASE /OPT:REF /OPT:ICF /LTCG /NODEFAULTLIB:LIBCMT ^
    /OUT:netspooflf.sys ^
    netspooflf.obj ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\ndis.lib" ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\wmilib.lib" ^
    "%SDK_ROOT%\c\ucrt\x64\libucrt.lib" ^
    "%SDK_ROOT%\c\lib\10.0.28000.0\um\x64\kernel32.lib"

if %ERRORLEVEL% NEQ 0 (
    echo Link FAILED
    exit /b 1
)

echo Build SUCCESS - netspooflf.sys created
copy netspooflf.sys C:\hv\output\

echo Driver copied to output directory