@echo off
REM ============================================================================
REM Build script for EPT/NPT Shadowing module
REM Compiles with /W4 /WX zero errors
REM ============================================================================

setlocal enabledelayedexpansion

REM Paths
set ROOT=%~dp0..\..
set SRC=%ROOT%\src\hvcore
set OUT=%ROOT%\src\build\out
set INCLUDES=-I"%SRC%\inc" -I"%SRC%\inc\abi" -I"%SRC%\inc\hardware" -I"%SRC%\core" -I"%SRC%\vmx" -I"%SRC%\svm"

REM Compiler flags
set CFLAGS=/nologo /W4 /WX /O2 /Ob2 /Oi /GL /GT /Gy /Zi /FS ^
    /D_AMD64_=1 /D_KERNEL_MODE=1 /DNTDDI_VERSION=0x0A00000B /DWINVER=0x0A00 ^
    /DMINCORE_VERSION=0x0A00 /DNT_PROCESSOR_GROUPS=1 ^
    /GF /Gy /GR- /EHsc- /kernel /guard:cf /sdl ^
    /Zc:strictStrings /Zc:throwingNew /Zc:rvalueCast ^
    /wd4200 /wd4201 /wd4214

set SOURCES_EPT=%SRC%\vmx\ept_shadow.c %SRC%\vmx\ept.c
set SOURCES_NPT=%SRC%\svm\npt_shadow.c %SRC%\svm\npt.c %SRC%\svm\shadow.c

echo [1/2] Compiling EPT Shadowing (Intel VT-x)...
cl %CFLAGS% %INCLUDES% /c %SOURCES_EPT% /Fo%OUT%\ept_shadow.obj 2>&1
if errorlevel 1 (
    echo [FAIL] EPT Shadow compilation failed
    exit /b 1
)
echo [OK] EPT Shadow compiled successfully

echo [2/2] Compiling NPT Shadowing (AMD SVM)...
cl %CFLAGS% %INCLUDES% /c %SOURCES_NPT% /Fo%OUT%\npt_shadow.obj 2>&1
if errorlevel 1 (
    echo [FAIL] NPT Shadow compilation failed
    exit /b 1
)
echo [OK] NPT Shadow compiled successfully

echo.
echo ============================================================================
echo BUILD PASSED: EPT/NPT Shadowing modules compiled with /W4 /WX zero errors
echo ============================================================================