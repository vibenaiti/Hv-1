; ============================================================================
; WDK 10.0.28000.2526 + Visual Studio 2022 BuildTools
; Security flags: /guard:cf, /Qspectre
; Linkage: /NODEFAULTLIB:LIBCMT (static runtime)
; ============================================================================

@echo off
title NetSpoof Lower-Filter P3 Build - x64 Security Hardening

REM ===========================================================================
; Step 1: Initialize Visual Studio Developer Command Prompt (x64)
REM -----------------------------------------------------------
REM This sets up: cl.exe, link.exe, NDK include/lib paths, and WDK environment.
REM Required before any compilation.
REM ===========================================================================
cmd /c ""C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" amd64\"

pushd "C:\hv\src\netspooflf"
echo.
echo == NetSpoof LF P3 Build ==
echo Working directory: %CD%
echo.

REM ===========================================================================
; -----------------------------------------------------------
; cl flags documented in constraints_report.txt Constraints 1-3 (IRQL safety)
; ===========================================================================
cl /nologo /c /kernel /WX- /GS /Oy- /Zi /D "_KERNEL_MODE_" /D "_AMD64_" \
   /D "NTDDI_VERSION=0x0A000000" \
   /I "%WDK_PATH%\include" \
   /I "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.40.33807\include" \
   /errorReport:queue \
   netspooflf.c

if errorlevel 1 (
    echo.
    echo ERROR: Compilation failed.
    popd
    exit /b 1
)

echo.
echo Compilation successful: netspooflf.obj generated.

REM ===========================================================================
; -----------------------------------------------------------
; Link flags critical for:
;   - /NODEFAULTLIB:LIBCMT  — prevents CRT dependency (MT-safe kernel mode)
;   - /guard:cf              — Control Flow Guard (security cookie)
;   - /Qspectre              — Spectre mitigation patterns
;   - /release               — driver subsystem release flag
;   - /opt:ref, /syslink       — optimize references, system linking
; ===========================================================================
link /nologo /driver /subsystem:native,10.0 /release /opt:ref /syslink \
   /guard:cf /Qspectre \
   /NODEFAULTLIB:LIBCMT \
   "netspooflf.obj" \
   /out:"netspooflf.sys" \
   /map:"netspooflf.map"

if errorlevel 1 (
    echo.
    echo ERROR: Linking failed.
    popd
    exit /b 1
)

echo.
echo Linking successful: netspooflf.sys generated.

REM ===========================================================================
; Step 4: Verify build output
; -----------------------------------------------------------
if exist netspooflf.sys (
    echo.
    echo == Build Output Verified ==
    dir netspooflf.sys
    echo.
    echo Build completed successfully.
) else (
    echo.
    echo ERROR: netspooflf.sys not found after linking.
    popd
    exit /b 1
)

popd
echo.
echo ===========================================================================
echo NetSpoof Lower-Filter P3 Build Complete
echo ===========================================================================

pause