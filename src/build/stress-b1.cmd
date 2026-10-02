@echo off
setlocal EnableExtensions EnableDelayedExpansion

set "N=%~1"
if not defined N set "N=5"
set "DWELL=%~2"
if not defined DWELL set "DWELL=1"
set "FAIL=0"
set "OUT=out\b1_stress.tmp"

for /L %%I in (1,1,%N%) do (
    out\hvctl.exe start >"!OUT!" 2>&1
    findstr /C:"[OK] hypervisor ON" "!OUT!" >nul || (
        echo [FAIL] cycle %%I start
        type "!OUT!"
        set "FAIL=1"
        goto :done
    )

    out\hvctl.exe status >"!OUT!" 2>&1
    findstr /C:"State=On Cpus=6 Guest=6 VmxOn=6" "!OUT!" >nul || (
        echo [FAIL] cycle %%I state-on
        type "!OUT!"
        set "FAIL=1"
        goto :done
    )

    powershell -NoProfile -Command "Start-Sleep -Seconds !DWELL!"

    out\hvctl.exe stop >"!OUT!" 2>&1
    findstr /C:"[OK] hypervisor OFF" "!OUT!" >nul || (
        echo [FAIL] cycle %%I stop
        type "!OUT!"
        set "FAIL=1"
        goto :done
    )

    out\hvctl.exe status >"!OUT!" 2>&1
    findstr /C:"State=Off Cpus=6 Guest=0 VmxOn=0" "!OUT!" >nul || (
        echo [FAIL] cycle %%I state-off
        type "!OUT!"
        set "FAIL=1"
        goto :done
    )

    for /F "tokens=2,3 delims==/ " %%A in ('findstr /B /C:"BackendPages=" "!OUT!"') do (
        if not "%%A"=="%%B" (
            echo [FAIL] cycle %%I page-balance %%A/%%B
            type "!OUT!"
            set "FAIL=1"
            goto :done
        )
    )

    echo [PASS] cycle %%I/%N%
)

:done
out\hvctl.exe status
if "!FAIL!"=="0" echo [PASS] B1 stress %N% cycles
exit /B !FAIL!
