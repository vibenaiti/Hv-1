#!/bin/bash
# build_luau_nocrt.sh v2 — arrays para paths com espaco (fix do word-splitting).
MSVC="C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/14.44.35207"
SDK="C:/hv/wdk/Microsoft.Windows.SDK.CPP.10.0.28000.1721/c"
VER="10.0.28000.0"
CL="$MSVC/bin/Hostx64/x64/cl.exe"
L="C:/hv/luau"
OUT="C:/hv/luau-obj-nocrt"
mkdir -p "$OUT"
INC=( "/I$SDK/Include/$VER/um" "/I$SDK/Include/$VER/shared" "/I$SDK/Include/$VER/winrt" "/I$SDK/Include/$VER/ucrt" "/I$MSVC/include"
      "/I$L/Common/include" "/I$L/Ast/include" "/I$L/Ast/src" "/I$L/Config/include" "/I$L/Bytecode/include" "/I$L/Bytecode/src"
      "/I$L/Compiler/include" "/I$L/Compiler/src" "/I$L/Inliner/include" "/I$L/Inliner/src" "/I$L/VM/include" "/I$L/VM/src" "/I$L/Require/include" )
FLAGS=( /nologo /O2 /GS- /EHs-c- /D_USE_STD_VECTOR_ALGORITHMS=0 /DLUA_USE_LONGJMP=1 /DLUAU_NOCRT_OWNJMP /DLUAU_NOCRT_CLOCK0 /std:c++17 /c )
FAIL=0; N=0
compile() {
  local dir="$1" pre="$2" f base
  for f in "$dir"/*.cpp; do
    [ -e "$f" ] || continue
    base=$(basename "$f" .cpp)
    if ! "$CL" "${FLAGS[@]}" "${INC[@]}" "$f" "/Fo$OUT/${pre}_${base}.obj" >/dev/null 2>&1; then
      echo "FAIL ${pre}_${base}"; FAIL=$((FAIL+1))
    fi
    N=$((N+1))
  done
}
compile "$L/VM/src" v
compile "$L/Ast/src" a
compile "$L/Config/src" g
compile "$L/Bytecode/src" b
compile "$L/Compiler/src" c
compile "$L/Inliner/src" i
compile "$L/Common/src" m
ls "$OUT"/*.obj > "$OUT/objs.rsp"
echo "LUAU_NOCRT: total=$N fails=$FAIL objs=$(ls "$OUT"/*.obj 2>/dev/null | wc -l)"
echo DONE
