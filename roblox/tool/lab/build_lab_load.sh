#!/usr/bin/env bash
# build_lab_load.sh — compila hvlab_load.c (DLL de bancada) -> C:\hv\lab\hvlab_load.dll
# User-mode: SDK um/ucrt + MSVC 14.44; sem WDK.
set -eu
MSVC=${MSVC:-C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207}
SDK=${SDK:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c}
SDKL=${SDKL:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721/c}
VER=${VER:-10.0.28000.0}
OUT=${OUT:-C:/hv/lab}
SRC=$(dirname "$0")/hvlab_load.c

mkdir -p "$OUT"
"$MSVC/bin/Hostx64/x64/cl.exe" /nologo /LD /GS- /W4 /O2 /D_AMD64_=1 /D_WIN64 \
  /I"$SDK/Include/$VER/ucrt" /I"$SDK/Include/$VER/um" /I"$SDK/Include/$VER/shared" /I"$MSVC/include" \
  /Fo:"$OUT/" /Fe:"$OUT/hvlab_load.dll" "$SRC" \
  /link /INCREMENTAL:NO /MACHINE:X64 \
  /LIBPATH:"$SDKL/um/x64" /LIBPATH:"$SDKL/ucrt/x64" /LIBPATH:"$MSVC/lib/x64" \
  kernel32.lib

sha256sum "$OUT/hvlab_load.dll"