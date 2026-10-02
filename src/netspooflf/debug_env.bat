; ============================================================================
; Purpose: Capture minidumps and Driver Verifier logs for P2 validation
; ============================================================================

; --- MINIDUMP CONFIGURATION ---
; Enable automatic minidump on bugcheck (Driver Verifier or accidental BSOD)

bcdedit /set crashdump enabled
bcdedit /set crashautoreboot false   ; Don't auto-reboot so we can capture dump

; Configure dump directory and type:
; Type 1 = small (16KB) user-mode dump
; Type 2 = kernel full (complete memory) - recommended for driver debugging
bcdedit /set {current} crashdumpdebugtype 2

; Set default dump folder (requires admin; alternatively use registry):
reg add "HKLM\SYSTEM\CurrentControlSet\Control\CrashControl" /v DumpFolder /d "C:\CrashDumps" /f

; Create dump directory (requires admin):
md C:\CrashDumps

; --- DRIVER VERIFIER CONFIGURATION ---

verifier /stdverbosity
verifier /driver netspooflf /enabled
verifier /driver netspooflf /tagging
verifier /driver netspooflf /poolcorruption
verifier /driver netspooflf /irqlstoplev
verifier /driver netspooflf /forcedines
verifier /driver netspooflf /ddm                  ; DMA domain violations
verifier /driver netspooflf /nvram               ; NVRAM fence checks

; Alternative: enable all flags at once

; Verifier log location:
; - Real-time monitoring: type "verifier /querieddrivers"

; To disable verifier when done:

; --- KERNEL LOGGING (ETW) ---

; Method 1: via logman (persistent session)
logman start NetSpoofLF_Trace -p "NetSpoofLfWPP" -o C:\NetSpoof\logs\etl\ntsfl_trace.etl -bs 256 -mode circular

; Method 2: via xperf (more detailed)

; To stop tracing:

; --- MINIDUMP CAPTURE DURING STRESS TEST ---
; When running -i 10000 -t 8 -pnp 0 -reload 0 -netreset 0:

; If BSOD 0xD1 or 0x50 occurs:
; 1. Machine auto-reboots (if crashdump enabled)
; 2. Dump saved to C:\CrashDumps\Mini###-##.dmp
; 3. Analyze with WinDbg:
;    windg -I
;    .dump /ma C:\CrashDumps\Mini###-##.dmp
; !analyze -v
; !icr

; If Driver Verifier violation:
; 2. Also appears in Event Viewer → Windows Logs → System
; 3. Full dump captured automatically (crashdump enabled)

; --- POST-TEST LOG ANALYSIS PROTOCOL ---

; 1. Check Driver Verifier logs:
   type "C:\Verifier\Logs\netspooflf.txt" | findstr /R /C:"[netspooflf]" > netspooflf_verifier.log

; 2. Check minidump if BSOD occurred:
   windg -I
   .dump /ma C:\CrashDumps\*.dmp
   !analyze -v
   > netspooflf_minidump_analysis.txt

; 3. Extract WPP trace data (if tracing enabled):
   tracerpt /filemode C:\NetSpoof\logs\wppetl.etl /out C:\NetSpoof\logs\wpp_log.txt
   findstr /C:"oidseen\|oidpatcur\|oidpatper\|spoofena\|spoofmac" C:\NetSpoof\logs\wpp_log.txt > netspooflf_telemetry.log

   a) Query OID_802_3_PERMANENT_ADDRESS via registry or NDIS query tool
   b) Expected: 02-AC-3E-02-B6-50 (spoofed)
   c) If CC28AA045A8F (real): spoofing lost — debug WPP logs for g_OidPatched[1] gaps

; --- DEBUG SCRIPT: run-with-debug.bat ---
@echo off
title NetSpoof LF Stress Test with Debug Capture

echo.
echo == NetSpoof LF Debug Session ==
echo.

; 1. Ensure crash dump enabled
bcdedit /set {current} crashdump enabled

; 2. Ensure verifier is enabled (if not already)
verifier /driver netspooflf /enabled

; 3. Create log directories
md C:\CrashDumps 2>nul
md C:\Verifier\Logs 2>nul
md C:\NetSpoof\logs 2>nul

; 4. Run stress test
echo Running stress test: netspooflf-stress.exe -i 10000 -t 8 -pnp 0 -reload 0 -netreset 0
echo.
netspooflf-stress.exe -i 10000 -t 8 -pnp 0 -reload 0 -netreset 0
exit_code=%errorlevel%

; 5. Post-test: check for minidumps
echo.
echo == Post-Test Debug Check ==
echo.

if exist C:\CrashDumps\*.dmp (
    echo Minidumps found — analyzing...
    windg -I
    .dump /ma C:\CrashDumps\*.dmp
    !analyze -v > netspooflf_analysis.txt
    echo Analysis saved to netspooflf_analysis.txt
) else (
    echo No minidumps found — checking verifier logs...
    type C:\Verifier\Logs\netspooflf.txt > netspooflf_verified.txt
    echo Verifier output saved to netspooflf_verified.txt
)

echo.
echo == Spoofing Validation ==
echo Query OID_802_3_PERMANENT_ADDRESS expected: 02-AC-3E-02-B6-50
echo If shows CC28AA045A8F: spoofing failed, investigate WPP telemetry.

pause