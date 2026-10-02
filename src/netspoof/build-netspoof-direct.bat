@echo off

set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
set WDK_ROOT=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526
set SDK_ROOT=C:\hv\wdk\Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721

call %VCVARS% amd64

set INCLUDE=%WDK_ROOT%\c\include\10.0.28000.0\km;%WDK_ROOT%\c\include\10.0.28000.0\shared;%WDK_ROOT%\c\include\10.0.28000.0\ucrt;%SDK_ROOT%\c\include\10.0.28000.0\ucrt;%SDK_ROOT%\c\include\10.0.28000.0\shared;%SDK_ROOT%\c\include\10.0.28000.0\um;%INCLUDE%
set LIB=%WDK_ROOT%\c\lib\10.0.28000.0\km\x64;%SDK_ROOT%\c\ucrt\x64;%SDK_ROOT%\c\um\x64;%LIB%

set SRC=C:\hv\src\netspoof
cd %SRC%

REM Compile
cl /c /nologo /W4 /O2 /Oi /GL /GS /Gy /Gw /Zi /Zc:inline /Zc:strictStrings /Zc:throwingNew /Zc:rvalueCast /Zc:forScope /Zc:implicitNoexcept ^
    /kernel /guard:cf /Qspectre ^
    /D _AMD64_ /D _M_AMD64 /D _WIN64 ^
    /D NTDDI_VERSION=0x0A0001B0 /D WINVER=0x0A00 /D _WIN32_WINNT=0x0A00 ^
    /D NDIS60 /D NDIS620 /D NDIS630 /D NDIS640 /D NDIS650 /D NDIS660 /D NDIS670 /D NDIS680 ^
    /I "%WDK_ROOT%\c\include\10.0.28000.0\km" ^
    /I "%WDK_ROOT%\c\include\10.0.28000.0\shared" ^
    /I "%SDK_ROOT%\c\include\10.0.28000.0\ucrt" ^
    /I "%SDK_ROOT%\c\include\10.0.28000.0\shared" ^
    netspoof.c

if %ERRORLEVEL% NEQ 0 (
    echo Compile FAILED
    exit /b 1
)

REM Link
link /nologo /driver /subsystem:native,10.0 /entry:DriverEntry /kernel /guard:cf /NXCOMPAT /DYNAMICBASE ^
    /RELEASE /OPT:REF /OPT:ICF /LTCG /NODEFAULTLIB:LIBCMT ^
    /OUT:netspoof.sys ^
    netspoof.obj ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\ntoskrnl.lib" ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\wdm.lib" ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\ndis.lib" ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\wmilib.lib" ^
    "%WDK_ROOT%\c\lib\10.0.28000.0\km\x64\BufferOverflowK.lib" ^
    "%SDK_ROOT%\c\ucrt\x64\libucrt.lib"

if %ERRORLEVEL% NEQ 0 (
    echo Link FAILED
    exit /b 1
)

echo Build SUCCESS - netspoof.sys created
copy netspoof.sys C:\Windows\System32\drivers\netspoof.sys
echo Driver copied to System32\drivers