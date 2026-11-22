#!/usr/bin/env bash
# build_bench.sh — v1.63 E4: compila o ALVO DE BANCADA (hv-bench-target.exe) e o PAYLOAD (hv-bench-payload.dll).
#
# Toolchain medido nesta máquina: MSVC 14.44.35207 (BuildTools) + Windows SDK 10.0.28000.1721
# (includes no pacote CPP; libs x64 no pacote .x64). Saída em C:/hv/bench/bin (não versionada).
# Uso: bash roblox/tool/bench/build_bench.sh [--quiet]
set -eu
MSVC=${MSVC:-C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207}
SDK=${SDK:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c}
SDKX=${SDKX:-C:/hv/wdk/Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721/c}
VER=${VER:-10.0.28000.0}
OUT=${OUT:-C:/hv/bench/bin}
SRC=$(cd "$(dirname "$0")" && pwd)
if command -v cygpath >/dev/null 2>&1; then SRC=$(cygpath -m "$SRC"); fi

mkdir -p "$OUT"
CL="$MSVC/bin/Hostx64/x64/cl.exe"
INCS=("/I$SDK/Include/$VER/um" "/I$SDK/Include/$VER/shared" "/I$SDK/Include/$VER/ucrt" "/I$MSVC/include")
LIBS=("/LIBPATH:$SDKX/um/x64" "/LIBPATH:$SDKX/ucrt/x64" "/LIBPATH:$MSVC/lib/x64")

echo "== bench: hv-bench-target.exe =="
"$CL" /nologo /O2 /MT /W4 /wd4100 /D_CRT_SECURE_NO_WARNINGS "${INCS[@]}" \
  "$SRC/hv-bench-target.c" /Fe:"$OUT/hv-bench-target.exe" /Fo:"$OUT/" \
  /link "${LIBS[@]}" user32.lib

echo "== bench: hv-bench-payload.dll (SEM CRT: manual-map-safe) =="
"$CL" /nologo /O2 /GS- /W4 /wd4100 /LD /D_CRT_SECURE_NO_WARNINGS "${INCS[@]}" \
  "$SRC/hv-bench-payload.c" /Fe:"$OUT/hv-bench-payload.dll" /Fo:"$OUT/" \
  /link /NODEFAULTLIB /ENTRY:DllMain "${LIBS[@]}" kernel32.lib

echo "== sha256 =="
sha256sum "$OUT/hv-bench-target.exe" "$OUT/hv-bench-payload.dll"
grep -c "hv-bench-target" "$OUT/hv-bench-target.exe" >/dev/null && echo "marker: hv-bench-target presente no exe"
grep -c "hv-bench-payload" "$OUT/hv-bench-payload.dll" >/dev/null && echo "marker: hv-bench-payload presente na dll"
echo "BUILD-BENCH-OK"
