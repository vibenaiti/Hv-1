# HV-2 v3.5.20 — stack scraping pelo único hook gravável; `WaitForSingleObjectEx` refutado

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. Onde dá para hookar (medido)

- `kernel32!WaitForSingleObjectEx` = `ff 25 ea060600` → **thunk RIP-relativo**, não trampolinizável.
  Idem `WaitForSingleObject`, `Sleep`, `SleepEx`.
- `kernelbase!WaitForSingleObjectEx` (implementação real, `48895c2408…`) é hookável (14 B) mas
  `VirtualProtectEx` devolve **87** no cliente.
- `user32!PeekMessageW` segue sendo o **único** ponto gravável.

## 2. Instrumento

- `hv_snoop`: slot ganhou **RSP na entrada** (`S_RSP=0x40`), no print e no JSON.
- `roblox/tool/probes/stack_scan.py`: scraping fora do alvo com os offsets MEDIDOS
  (`LS_global=0x60`, `GS_mainthread=0x1E0`, `LG_DELTA=0x90`, `gt_tt=6`) — os `0x00/0x08` da diretiva
  estão errados para esta build.
- `roblox/tool/probes/selftest_validator.py`: controle positivo plantando o `L` real no alvo.

## 3. Medições

```
SELFTEST=PASS (candidatos=2) — 256 B plantados, 0.17 ms

cliente: L(findstate)=0x228100060D0 · rsp(PeekMessageW)=0xB3F7BFFB88
lidos=1144 B (pedido 16384) · qwords=143 · ret_addrs=10 · lua_State=0 · 0.17 ms
comparação com findstate: NÃO apareceu
```

Só 1144 B da pilha são legíveis e neles não há `lua_State` válida nem o `L` do jogo: a thread do
message pump não carrega a VM. O scraping é rápido (<1 ms) mas não entrega a L por esse hook.

## 4. Injeção de Lua

Bloqueada por **RVA desconhecido** (`luau_load`/`luaL_loadstring`/`lua_pcall`); `0x2691BD0` refutado
(recebe struct). A primitiva de chamada já está provada (`hv_b1 --expect-arith`), então falta o RVA.
