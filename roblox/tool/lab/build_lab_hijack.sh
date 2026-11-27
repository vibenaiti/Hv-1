#!/usr/bin/env bash
# build_lab_hijack.sh — compila hvlab_hijack.c (primitiva 3: hijack de KTRAP_FRAME) -> C:\hv\lab\hvlab_hijack.sys
# Mesmo toolchain do build_lab_exec.sh (MSVC 14.44 + WDK 10.0.28000.2526), /nodefaultlib obrigatorio.
set -eu
MSVC=${MSVC:-C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207}
WDK=${WDK:-C:/hv/wdk/Microsoft.Windows.WDK.x64.10.0.28000.2526/c}
SDK=${SDK:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c}
VER=${VER:-10.0.28000.0}
OUT=${OUT:-C:/hv/lab}
SRC=$(dirname "$0")/hvlab_hijack.c

mkdir -p "$OUT"
"$MSVC/bin/Hostx64/x64/cl.exe" /nologo /kernel /GS- /W4 /O2 /D_AMD64_=1 /D_WIN64 /DPOOL_NX_OPTIN=1 \
  /I"$WDK/Include/$VER/km" /I"$WDK/Include/$VER/km/crt" /I"$SDK/Include/$VER/shared" /I"$MSVC/include" \
  /Fo:"$OUT/" /c "$SRC"

"$MSVC/bin/Hostx64/x64/link.exe" /nologo /driver /entry:DriverEntry /subsystem:native /nodefaultlib \
  /machine:x64 /out:"$OUT/hvlab_hijack.sys" "$OUT/hvlab_hijack.obj" \
  /LIBPATH:"$WDK/Lib/$VER/km/x64" ntoskrnl.lib hal.lib BufferOverflowFastFailK.lib

sha256sum "$OUT/hvlab_hijack.sys"