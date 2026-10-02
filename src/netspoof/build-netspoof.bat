@echo off
REM Requires: Visual Studio 2022 BuildTools + WDK

set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
set SRC=C:\hv\src\netspoof
set WDK_PROPS=C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\build\native\Microsoft.Windows.WDK.x64.props

call %VCVARS% x64

cd %SRC%

REM Create minimal vcxproj for NDIS LWF driver
echo <Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003"> > netspoof.vcxproj
echo   <Import Project="%WDK_PROPS%" /> >> netspoof.vcxproj
echo   <PropertyGroup> >> netspoof.vcxproj
echo     <ConfigurationType>Driver</ConfigurationType> >> netspoof.vcxproj
echo     <TargetName>netspoof</TargetName> >> netspoof.vcxproj
echo     <PlatformToolset>WindowsKernelModeDriver10.0</PlatformToolset> >> netspoof.vcxproj
echo     <WindowsTargetPlatformVersion>10.0.28000.0</WindowsTargetPlatformVersion> >> netspoof.vcxproj
echo   </PropertyGroup> >> netspoof.vcxproj
echo   <ItemGroup> >> netspoof.vcxproj
echo     <ClCompile Include="netspoof.c" /> >> netspoof.vcxproj
echo   </ItemGroup> >> netspoof.vcxproj
echo   <ItemGroup> >> netspoof.vcxproj
echo     <None Include="netspoof.inf" /> >> netspoof.vcxproj
echo   </ItemGroup> >> netspoof.vcxproj
echo </Project> >> netspoof.vcxproj

msbuild netspoof.vcxproj /p:Configuration=Release /p:Platform=x64 /v:minimal

if %ERRORLEVEL% EQU 0 (
    copy Release\x64\netspoof.sys C:\Windows\System32\drivers\netspoof.sys
    echo Build SUCCESS - driver copied to System32\drivers
) else (
    echo Build FAILED
    exit /b 1
)