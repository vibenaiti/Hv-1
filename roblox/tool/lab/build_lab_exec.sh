#!/usr/bin/env bash
# build_lab_exec.sh — compila o modulo one-shot do D1 (hvlab_exec.c -> hvlab_exec.sys).
# Medido em 2026-11-21 (MSVC 14.44.35207 + WDK 10.0.28000.2526): cl /W4 sem warnings, link /nodefaultlib ok.
# Saida: C:\hv\lab\hvlab_exec.sys  (sha256 medido: 740f6f0fd0dd5ab7e5fa8db37cc9eefaf00cc26c448fadcadc4829083cf1d00a, 7680 B)
# Depois: kdu.exe -prv 30 -map C:/hv/lab/hvlab_exec.sys  e ler C:\hv\lab\hvlab_exec.log
set -eu
MSVC=${MSVC:-C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207}
WDK=${WDK:-C:/hv/wdk/Microsoft.Windows.WDK.x64.10.0.28000.2526/c}
SDK=${SDK:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c}
VER=${VER:-10.0.28000.0}
OUT=${OUT:-C:/hv/lab}
SRC=$(dirname "$0")/hvlab_exec.c

mkdir -p "$OUT"
"$MSVC/bin/Hostx64/x64/cl.exe" /nologo /kernel /GS- /W4 /O2 /D_AMD64_=1 /D_WIN64 /DPOOL_NX_OPTIN=1 \
  /I"$WDK/Include/$VER/km" /I"$WDK/Include/$VER/km/crt" /I"$SDK/Include/$VER/shared" /I"$MSVC/include" \
  /Fo:"$OUT/" /c "$SRC"

"$MSVC/bin/Hostx64/x64/link.exe" /nologo /driver /entry:DriverEntry /subsystem:native /nodefaultlib \
  /machine:x64 /out:"$OUT/hvlab_exec.sys" "$OUT/hvlab_exec.obj" \
  /LIBPATH:"$WDK/Lib/$VER/km/x64" ntoskrnl.lib hal.lib BufferOverflowFastFailK.lib

sha256sum "$OUT/hvlab_exec.sys"
