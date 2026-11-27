#!/usr/bin/env bash
# verify-dr.sh — valida injecao + captura do interceptor por hardware breakpoint.
#
# O que ele mede, nesta ordem:
#   1. build dos dois artefatos (DLL em nome alternativo + controlador);
#   2. CONTROLE: drvictim.exe -> hv_dr --victim-hot -> exige DR=PASS com os argumentos EXATOS
#      (rcx=0xA1A1A1A1, r8=0xC3C3, r9=0xD4D4, buffer 5A*16 em rdx), alvo vivo e 4/4 desarmados;
#   3. CLIENTE VIVO: hv_dr --targets -> reporta hmodule/error_code/stage. Nao se exige sucesso:
#      exige-se que o resultado seja MEDIDO e que o cliente continue vivo e sem hook vazado;
#   4. SetThreadContext (base do armamento) em 6 threads do cliente.
#
# Exit: 0 = controle PASS e cliente ileso; 1 = qualquer exigencia violada; 2 = pre-condicao ausente.
#
# Uso: bash roblox/tool/verify-dr.sh [--seconds N]
set -u
cd "$(dirname "$0")/../.." || exit 2
PY="${PY:-C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe}"
HV="${HV:-C:/hv}"
DLL="${DLL:-C:/hv/dr_i2.dll}"
SECONDS_OBS=3
[ "${1:-}" = "--seconds" ] && SECONDS_OBS="${2:-3}"

P=0; F=0
ck(){ if [ "$2" = "$3" ]; then P=$((P+1)); echo "PASS $1 ($2)"; else F=$((F+1)); echo "FAIL $1 got=$2 want=$3"; fi; }
T="$HV/verifydr.$$"

echo "== 1. build =="
O1=$(cmd.exe /c 'C:\Users\Administrator\work\hv-1\roblox\build\build-dri2.bat' 2>&1)
O2=$(cmd.exe /c 'C:\Users\Administrator\work\hv-1\roblox\build\build-hvdr.bat' 2>&1)
echo "$O1" | grep -E "BUILD-OK|BUILD-FAIL" | sed 's/^/    /'
echo "$O2" | grep -E "BUILD-OK|BUILD-FAIL" | sed 's/^/    /'
ck "build dr_i2.dll" "$(echo "$O1" | grep -c 'BUILD-OK C:\\hv\\dr_i2.dll')" "1"
ck "build hv_dr.exe" "$(echo "$O2" | grep -c 'BUILD-OK C:\\hv\\hv_dr.exe')" "1"

echo "== 2. controle (VEH + DR + argumentos exatos) =="
taskkill /F /IM drvictim.exe >/dev/null 2>&1; sleep 1
"$HV/drvictim.exe" > "$T.v.log" 2>&1 &
for _ in $(seq 1 20); do grep -q hot_rva "$T.v.log" 2>/dev/null && break; sleep 0.25; done
VP=$(grep -o 'drvictim pid=[0-9]*' "$T.v.log" | head -1 | cut -d= -f2)
RVA=$(grep -o 'hot_rva=0x[0-9A-Fa-f]*' "$T.v.log" | head -1 | cut -d= -f2)
"$HV/hv_dr.exe" "$VP" --module drvictim.exe --dll "$DLL" --victim-hot "$RVA" \
  --seconds "$SECONDS_OBS" --out "$T.ctl.json" > "$T.ctl.log" 2>&1
RC=$?
echo "    hv_dr exit=$RC · $(grep -oE 'hits=[0-9]+' "$T.ctl.log" | head -1)"
ck "controle DR=PASS (exit 0)" "$RC" "0"
ck "stage=2 (VEH instalado)" "$(grep -c 'stage=2' "$T.ctl.log")" "1"
ck "rcx/r8/r9 exatos" "$(grep -c 'rcx=0xA1A1A1A1 rdx=0x[0-9A-F]* r8=0xC3C3 r9=0xD4D4' "$T.ctl.log")" "1"
ck "buffer 5A*16 em rdx" "$(grep -c 'head@rdx=5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A (ok=1)' "$T.ctl.log")" "1"
ck "4/4 DRs desarmados" "$(grep -c 'desarmadas=4/4' "$T.ctl.log")" "1"
ck "alvo vivo apos o disparo" "$(grep -c 'alvo_vivo=sim' "$T.ctl.log")" "1"
ck "JSON do controle (hits=1, rcx, alive)" "$("$PY" -c "
import json,sys
d=json.load(open(sys.argv[1]))
print(d['hits']==1 and d['slots'][0]['rcx']==0xA1A1A1A1 and d['alive'])" "$T.ctl.json" 2>&1)" "True"

echo "== 3. cliente vivo (injecao + armamento) =="
LIVE=$(tasklist | grep -i '^RobloxPlayerBeta.exe' | awk '{print $2}' | head -1)
if [ -z "$LIVE" ]; then
  echo "SKIP cliente ausente (pre-condicao de ambiente)"
else
  "$HV/hv_dr.exe" "$LIVE" --module RobloxPlayerBeta.exe --dll "$DLL" --try-crt \
    --targets 0x2664200,0x2665690,0x26a0350,0x43752b0 --seconds "$SECONDS_OBS" \
    --out "$T.cold.json" > "$T.cold.log" 2>&1
  RC=$?
  HM=$(grep -oE 'hmodule=0x[0-9A-Fa-f]+' "$T.cold.log" | head -1)
  ERR=$(grep -oE 'getlasterror=[0-9]+' "$T.cold.log" | head -1 | cut -d= -f2)
  CRT=$(grep -oE 'crt: create_err=[0-9]+ exit=0x[0-9A-Fa-f]+' "$T.cold.log" | head -1)
  echo "    exit=$RC · $HM · $ERR · $CRT"
  echo "    (577=ERROR_INVALID_IMAGE_HASH: o loader do cliente recusa imagem nao assinada)"
  ck "hook restaurado (sem vazamento)" "$(grep -c 'hook.restaurado=1' "$T.cold.log")" "1"
  ck "cliente vivo" "$(tasklist | grep -ci '^RobloxPlayerBeta.exe')" "1"
  ck "JSON do caminho de falha com error_code" "$("$PY" -c "
import json,sys
d=json.load(open(sys.argv[1]))
print('error_code' in d and 'hmodule' in d and 'dr_armed' in d)" "$T.cold.json" 2>&1)" "True"
  ck "prologo do PeekMessageW intacto" "$("$PY" - "$LIVE" <<'PYEOF'
import ctypes, ctypes.wintypes as wt, sys
k32=ctypes.WinDLL('kernel32',use_last_error=True); k32.OpenProcess.restype=wt.HANDLE
class ME(ctypes.Structure):
    _fields_=[("dwSize",wt.DWORD),("th32ModuleID",wt.DWORD),("th32ProcessID",wt.DWORD),("GlblcntUsage",wt.DWORD),
              ("ProccntUsage",wt.DWORD),("modBaseAddr",ctypes.POINTER(ctypes.c_byte)),("modBaseSize",wt.DWORD),
              ("hModule",wt.HMODULE),("szModule",ctypes.c_wchar*256),("szExePath",ctypes.c_wchar*260)]
pid=int(sys.argv[1]); k32.CreateToolhelp32Snapshot.restype=wt.HANDLE
snap=k32.CreateToolhelp32Snapshot(0x8|0x10,pid); me=ME(); me.dwSize=ctypes.sizeof(me)
base=None; ok=k32.Module32FirstW(snap,ctypes.byref(me))
while ok:
    if me.szModule.lower()=='user32.dll': base=ctypes.cast(me.modBaseAddr,ctypes.c_void_p).value; break
    ok=k32.Module32NextW(snap,ctypes.byref(me))
k32.CloseHandle(snap)
u=ctypes.WinDLL('user32'); rva=ctypes.cast(u.PeekMessageW,ctypes.c_void_p).value-ctypes.cast(u._handle,ctypes.c_void_p).value
h=k32.OpenProcess(0x0410,False,pid); b=ctypes.create_string_buffer(4); g=ctypes.c_size_t(0)
k32.ReadProcessMemory(wt.HANDLE(h),ctypes.c_void_p(base+rva),b,4,ctypes.byref(g))
print(b.raw[:2].hex()!='ff25')
PYEOF
)" "True"

  echo "== 4. SetThreadContext (base do armamento) =="
  "$PY" - "$LIVE" <<'PYEOF' > "$T.ctx.log" 2>&1
import ctypes, ctypes.wintypes as wt, sys
k32=ctypes.WinDLL('kernel32',use_last_error=True); k32.OpenThread.restype=wt.HANDLE
class TE(ctypes.Structure):
    _fields_=[("dwSize",wt.DWORD),("cntUsage",wt.DWORD),("th32ThreadID",wt.DWORD),("th32OwnerProcessID",wt.DWORD),
              ("tpBasePri",wt.LONG),("tpDeltaPri",wt.LONG),("dwFlags",wt.DWORD)]
class C(ctypes.Structure):
    _fields_=[("ContextFlags",wt.DWORD),("_pad",ctypes.c_byte*4),("_x",ctypes.c_byte*1232)]
pid=int(sys.argv[1]); k32.CreateToolhelp32Snapshot.restype=wt.HANDLE
snap=k32.CreateToolhelp32Snapshot(0x4,0); te=TE(); te.dwSize=ctypes.sizeof(te)
n=ok=0; r=k32.Thread32First(snap,ctypes.byref(te))
while r and n<6:
    if te.th32OwnerProcessID==pid:
        h=k32.OpenThread(0x0008|0x0010,False,te.th32ThreadID)
        if h:
            c=C(); c.ContextFlags=0x00100013
            if k32.GetThreadContext(wt.HANDLE(h),ctypes.byref(c)) and k32.SetThreadContext(wt.HANDLE(h),ctypes.byref(c)): ok+=1
            n+=1; k32.CloseHandle(h)
    r=k32.Thread32Next(snap,ctypes.byref(te))
print("setcontext %d/%d" % (ok,n))
PYEOF
  ck "SetThreadContext 6/6" "$(grep -oE 'setcontext [0-9]+/[0-9]+' "$T.ctx.log")" "setcontext 6/6"
fi
taskkill /F /IM drvictim.exe >/dev/null 2>&1
rm -f "$T"*
echo
echo "RESULTADO verify-dr: $P PASS / $F FAIL"
[ "$F" = "0" ] || exit 1