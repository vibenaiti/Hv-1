#!/bin/bash
# build_vm_only.sh — v1.68: compila + linka o runtime Luau nocrt (vm-only) para injecao no cliente.
# Uso: bash build_vm_only.sh   (gera C:/hv/vm-only.dll + .map; os objs do Luau vem de build_luau_nocrt.sh)
set -u
MSVC="C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207"
SDK="C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c"
SDKX64="C:/hv/wdk/Microsoft.Windows.SDK.CPP.x64.10.0.28000.1721/c"
VER="10.0.28000.0"
L="C:/hv/luau"
OBJ="C:/hv/luau-obj-nocrt"
HERE="$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)"   # path NATIVO p/ lib.exe/cl.exe
OUT="C:/hv/vm-only.dll"
BUILD="C:/hv/vmb"
mkdir -p "$BUILD"
INC=( "/I$SDK/Include/$VER/um" "/I$SDK/Include/$VER/shared" "/I$SDK/Include/$VER/ucrt" "/I$MSVC/include"
      "/I$L/VM/include" "/I$L/Compiler/include" )
FLAGS=( /nologo /O2 /GS- /EHs-c- /D_USE_STD_VECTOR_ALGORITHMS=0 /DLUA_USE_LONGJMP=1 /DLUAU_NOCRT_OWNJMP /DLUAU_NOCRT_CLOCK0 /std:c++17 /c )
# 1. import libs dos shims (defs -> .lib)
"$MSVC/bin/Hostx64/x64/lib.exe" /nologo /def:"$HERE/ucrt_extra.def" /out:"$BUILD/ucrt_extra.lib" /machine:x64 || exit 1
"$MSVC/bin/Hostx64/x64/lib.exe" /nologo /def:"$HERE/ntdll_csh.def"   /out:"$BUILD/ntdll_csh.lib"   /machine:x64 || exit 1
# 2. runtime + par ASM setjmp/longjmp + shims (allocator/errno/TLS/operator new + stubs)
"$MSVC/bin/Hostx64/x64/cl.exe" "${FLAGS[@]}" "${INC[@]}" "$HERE/vm_only_v9.cpp" "/Fo$BUILD/vm_only_v9.obj" || exit 1
"$MSVC/bin/Hostx64/x64/cl.exe" "${FLAGS[@]}" "${INC[@]}" "$HERE/shims.cpp" "/Fo$BUILD/shims.obj" || exit 1
"$MSVC/bin/Hostx64/x64/ml64.exe" /nologo /c /Fo"$BUILD/hv_jmp.obj" "$HERE/hv_jmp.asm" || exit 1
# 3. link: /NODEFAULTLIB + /ENTRY:HvBoot; import libs primeiro, shims do projeto, libcmt (chkstk) por ULTIMO
"$MSVC/bin/Hostx64/x64/link.exe" /nologo /DLL /NODEFAULTLIB /ENTRY:HvBoot /INCLUDE:__chkstk \
  /OUT:"$OUT" /MAP:"C:/hv/vm-only.map" \
  /LIBPATH:"$SDKX64/um/x64" /LIBPATH:"$SDKX64/ucrt/x64" /LIBPATH:"$MSVC/lib/x64" \
  "$BUILD/vm_only_v9.obj" "$BUILD/shims.obj" "$BUILD/hv_jmp.obj" "@$OBJ/objs.rsp" \
  "$BUILD/ucrt_extra.lib" "$BUILD/ntdll_csh.lib" kernel32.lib user32.lib gdi32.lib wininet.lib libcmt.lib || exit 1
echo "BUILD-OK $OUT ($(stat -c %s "$OUT" 2>/dev/null) bytes)"
